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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "hardware/blitter.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u16 kACopy = 0x09F0;
constexpr u16 kClear = 0x0100;
constexpr u16 kAOrB = 0x0DFC;

// A bitplane of 32 by 16 pixels for the lines, 4 bytes a row.
constexpr u32 kPlane = 0x1000;
constexpr u32 kPlaneEnd = kPlane + 16 * 4;
constexpr i16 kRowBytes = 4;

// A line as a program sets it up: BLTCON0 and BLTCON1, the error term in
// BLTAPTL, the slopes in BLTAMOD and BLTBMOD, the word of the first pixel
// in BLTCPT, and BLTSIZE.
struct Line {
    u16 con0;
    u16 con1;
    u16 aptl;
    i16 amod;
    i16 bmod;
    u32 cpt;
    u16 size;
};

using Words = std::vector<std::pair<u32, u16>>;

// The minterm's result a bit at a time, the slow way.
u16 by_bits(u32 minterm, u16 a, u16 b, u16 c) {
    u16 result = 0;
    for (u32 bit = 0; bit < 16; ++bit) {
        const u32 index = (((a >> bit) & 1) << 2) | (((b >> bit) & 1) << 1) | ((c >> bit) & 1);
        result = static_cast<u16>(result | (((minterm >> index) & 1) << bit));
    }
    return result;
}

struct Rig {
    std::vector<u8> memory;
    Blitter blitter;

    explicit Rig(u32 bytes = 0x10000) : memory(bytes) {
        blitter.reset();
        blitter.set_memory(memory.data(), static_cast<u32>(memory.size()));
        blitter.write_word(Blitter::BLTAFWM, 0xFFFF);
        blitter.write_word(Blitter::BLTALWM, 0xFFFF);
    }

    void put(u32 at, u16 word) {
        memory[at] = static_cast<u8>(word >> 8);
        memory[at + 1] = static_cast<u8>(word);
    }

    u16 get(u32 at) const {
        return static_cast<u16>(memory[at] << 8 | memory[at + 1]);
    }

    void set_pointer(u32 reg, u32 at) {
        blitter.write_word(reg, static_cast<u16>(at >> 16));
        blitter.write_word(reg + 2, static_cast<u16>(at));
    }

    void set_modulo(u32 reg, i16 value) {
        blitter.write_word(reg, static_cast<u16>(value));
    }

    void run(u16 con0, u16 con1, u32 words, u32 lines) {
        blitter.write_word(Blitter::BLTCON0, con0);
        blitter.write_word(Blitter::BLTCON1, con1);
        blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((lines << 6) | words));
    }

    // What a line routine sets once: the pixel, the texture and the
    // plane's modulos. The masks are $FFFF already.
    void line_setup(u16 texture = 0xFFFF) {
        blitter.write_word(Blitter::BLTADAT, 0x8000);
        blitter.write_word(Blitter::BLTBDAT, texture);
        set_modulo(Blitter::BLTCMOD, kRowBytes);
        set_modulo(Blitter::BLTDMOD, kRowBytes);
    }

    // What it sets for each line, all but BLTSIZE; only BLTAPTL of BLTAPT.
    void load(const Line& line, u32 dpt) {
        blitter.write_word(Blitter::BLTCON0, line.con0);
        blitter.write_word(Blitter::BLTCON1, line.con1);
        blitter.write_word(Blitter::BLTAPTL, line.aptl);
        set_modulo(Blitter::BLTAMOD, line.amod);
        set_modulo(Blitter::BLTBMOD, line.bmod);
        set_pointer(Blitter::BLTCPTH, line.cpt);
        set_pointer(Blitter::BLTDPTH, dpt);
    }

    void draw(const Line& line, u32 dpt) {
        load(line, dpt);
        blitter.write_word(Blitter::BLTSIZE, line.size);
    }

    void draw(const Line& line) { draw(line, line.cpt); }

    // Every word of the plane is as words has it, 0 where it has none.
    void expect_plane(const Words& words) const {
        for (u32 at = kPlane; at < kPlaneEnd; at += 2) {
            u16 want = 0;
            for (const auto& [addr, word] : words) {
                if (addr == at) {
                    want = word;
                }
            }
            CHECK_EQ(get(at), want);
        }
    }
};

// A written hook that calls run from within the write once, as a tick
// landing while a write holds the blitter does.
struct NestedRun {
    explicit NestedRun(Blitter* target) : blitter(target) {}
    Blitter* blitter;
    u32 budget = 4096;
    bool ran = false;
    bool ended = true;
};

void run_nested(void* ctx, u32, u32) {
    auto& nested = *static_cast<NestedRun*>(ctx);
    if (!nested.ran) {
        nested.ran = true;
        nested.ended = nested.blitter->run(nested.budget);
    }
}

void a_plain_blit_copies_a_to_d() {
    Rig r;
    r.put(0x100, 0x1234);
    r.put(0x102, 0x5678);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTBPTH, 0x800);
    r.set_pointer(Blitter::BLTCPTH, 0x900);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0, 2, 1);
    CHECK_EQ(r.get(0x200), 0x1234u);
    CHECK_EQ(r.get(0x202), 0x5678u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x104u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x204u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTBPTH), 0x800u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x900u);
    CHECK(!r.blitter.zero());
    // The processor's blit ends with its write: the blitter is not busy.
    CHECK(!r.blitter.busy());
}

void clear_writes_zero_and_sets_bzero() {
    Rig r;
    for (u32 at = 0x200; at < 0x208; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTCPTH, 0x800);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kClear, 0, 2, 2);
    for (u32 at = 0x200; at < 0x208; at += 2) {
        CHECK_EQ(r.get(at), 0u);
    }
    // The destination pointer moves on; the disabled sources' do not.
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x208u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x800u);
    CHECK(r.blitter.zero());
}

// A or B through the minterm, with both sources shifted and A's first and
// last words masked.
void a_or_b_shifts_carries_between_words_and_masks_a() {
    Rig r;
    r.put(0x100, 0xFFFF);
    r.put(0x102, 0xFFFF);
    r.put(0x200, 0x0001);
    r.put(0x202, 0x0000);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTBPTH, 0x200);
    r.set_pointer(Blitter::BLTDPTH, 0x300);
    r.blitter.write_word(Blitter::BLTAFWM, 0xF0F0);
    r.blitter.write_word(Blitter::BLTALWM, 0x0F0F);
    // ASH 1 in BLTCON0, BSH 3 in BLTCON1.
    r.run(static_cast<u16>(kAOrB | 0x1000), 0x3000, 2, 1);
    // A: $F0F0 shifted right one is $7878; $0F0F takes the carry's low bit
    // on top, a 0, and is $0787. B: $0001 loses its bit, then $0000 takes
    // it at the top as $2000.
    CHECK_EQ(r.get(0x300), 0x7878u);
    CHECK_EQ(r.get(0x302), 0x2787u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x104u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTBPTH), 0x204u);
}

// The bits shifted out of a row's last word lead the next row's first.
void the_shifted_bits_carry_into_the_next_row() {
    Rig r;
    r.put(0x100, 0x0001);
    r.put(0x102, 0x0000);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(static_cast<u16>(kACopy | 0x1000), 0, 1, 2);
    CHECK_EQ(r.get(0x200), 0u);
    CHECK_EQ(r.get(0x202), 0x8000u);
}

// A, B and C disabled take their data registers, and their pointers stay.
void disabled_channels_take_their_data_registers() {
    Rig r;
    r.set_pointer(Blitter::BLTAPTH, 0x800);
    r.set_pointer(Blitter::BLTBPTH, 0x900);
    r.set_pointer(Blitter::BLTCPTH, 0xA00);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTADAT, 0xFFFF);
    r.blitter.write_word(Blitter::BLTBDAT, 0x00FF);
    r.blitter.write_word(Blitter::BLTCDAT, 0xF0F0);
    r.run(0x0180, 0, 1, 1);  // D enabled, minterm A and B and C
    CHECK_EQ(r.get(0x200), 0x00F0u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x800u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTBPTH), 0x900u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0xA00u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x202u);
}

void modulos_step_the_pointers_to_the_next_row() {
    Rig r;
    r.put(0x100, 0x1111);
    r.put(0x102, 0x2222);
    r.put(0x108, 0x3333);
    r.put(0x10A, 0x4444);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x300);
    r.set_modulo(Blitter::BLTAMOD, 4);
    r.set_modulo(Blitter::BLTDMOD, 4);
    r.run(kACopy, 0, 2, 2);
    CHECK_EQ(r.get(0x300), 0x1111u);
    CHECK_EQ(r.get(0x302), 0x2222u);
    CHECK_EQ(r.get(0x308), 0x3333u);
    CHECK_EQ(r.get(0x30A), 0x4444u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x110u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x310u);
}

void descending_runs_from_the_bottom_right_up() {
    Rig r;
    r.put(0x100, 0x1111);
    r.put(0x102, 0x2222);
    r.put(0x108, 0x3333);
    r.put(0x10A, 0x4444);
    r.set_pointer(Blitter::BLTAPTH, 0x10A);
    r.set_pointer(Blitter::BLTDPTH, 0x30A);
    r.set_modulo(Blitter::BLTAMOD, 4);
    r.set_modulo(Blitter::BLTDMOD, 4);
    r.run(kACopy, 0x0002, 2, 2);
    CHECK_EQ(r.get(0x30A), 0x4444u);
    CHECK_EQ(r.get(0x308), 0x3333u);
    CHECK_EQ(r.get(0x302), 0x2222u);
    CHECK_EQ(r.get(0x300), 0x1111u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x0FAu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x2FAu);
}

// Descending fetches the rightmost word first, so that is the one the first
// word mask reaches.
void descending_masks_the_word_it_fetches_first() {
    Rig r;
    r.put(0x100, 0xFFFF);
    r.put(0x102, 0xFFFF);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.blitter.write_word(Blitter::BLTAFWM, 0xFF00);
    r.blitter.write_word(Blitter::BLTALWM, 0x00FF);
    r.run(kACopy, 0x0002, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFF00u);
    CHECK_EQ(r.get(0x200), 0x00FFu);
}

void bzero_follows_the_last_blit() {
    Rig r;
    r.put(0x100, 0x8001);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0, 1, 1);
    CHECK(!r.blitter.zero());
    r.run(kClear, 0, 1, 1);
    CHECK(r.blitter.zero());
}

void fetches_and_writes_outside_chip_memory_reach_nothing() {
    Rig r;
    r.put(0x0FFFE, 0xCAFE);
    r.set_pointer(Blitter::BLTAPTH, 0x0FFFE);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0, 2, 1);
    CHECK_EQ(r.get(0x200), 0xCAFEu);
    CHECK_EQ(r.get(0x202), 0u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x10002u);

    // A destination past the end writes what fits and skips the rest.
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x0FFFE);
    r.put(0x100, 0x1234);
    r.put(0x102, 0x5678);
    r.run(kACopy, 0, 2, 1);
    CHECK_EQ(r.get(0x0FFFE), 0x1234u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x10002u);

    r.set_pointer(Blitter::BLTAPTH, 0xFFFFFFFC);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0, 1, 1);
    CHECK_EQ(r.get(0x200), 0u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0xFFFFFFFEu);
}

// Inclusive and exclusive fill from FCI: a set input bit turns the carry
// over, inclusive keeping the bit too. Without descending the fill is not
// used.
void fill_between_the_edges_in_both_modes() {
    Rig r;
    r.put(0x100, 0xAAAA);
    const auto fill = [&](u16 con1) {
        r.set_pointer(Blitter::BLTAPTH, 0x100);
        r.set_pointer(Blitter::BLTDPTH, 0x200);
        r.run(kACopy, con1, 1, 1);
        return r.get(0x200);
    };
    // DESC with IFE or EFE, FCI clear and set.
    CHECK_EQ(fill(0x000A), 0xEEEEu);
    CHECK_EQ(fill(0x0012), 0x6666u);
    CHECK_EQ(fill(0x000E), 0xBBBBu);
    CHECK_EQ(fill(0x0016), 0x9999u);
    CHECK_EQ(fill(0x0008), 0xAAAAu);
    // A row with no input bit fills whole or empty from FCI, so BZERO
    // follows the filled result, not the minterm's.
    r.put(0x100, 0x0000);
    CHECK_EQ(fill(0x0016), 0xFFFFu);
    CHECK(!r.blitter.zero());
    CHECK_EQ(fill(0x0012), 0u);
    CHECK(r.blitter.zero());
}

// The carry runs on from a row's right word into the word to its left.
void fill_carries_across_a_rows_words() {
    Rig r;
    r.put(0x100, 0x8000);
    r.put(0x102, 0x0001);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(kACopy, 0x0012, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFFFFu);
    CHECK_EQ(r.get(0x200), 0x7FFFu);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(kACopy, 0x000A, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFFFFu);
    CHECK_EQ(r.get(0x200), 0xFFFFu);
}

// Each row starts its fill carry at FCI.
void fill_starts_each_rows_carry_at_fci() {
    Rig r;
    r.put(0x100, 0x0000);
    r.put(0x102, 0x0001);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(kACopy, 0x0016, 1, 2);
    CHECK_EQ(r.get(0x202), 0u);
    CHECK_EQ(r.get(0x200), 0xFFFFu);
}

// The fill follows the shifted and masked A output.
void fill_follows_a_shift_and_a_mask() {
    Rig r;
    // ASH 4 in descending mode moves the edge to bit 7 of both words.
    r.put(0x100, 0x0008);
    r.put(0x102, 0x0008);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(static_cast<u16>(kACopy | 0x4000), 0x0012, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFF80u);
    CHECK_EQ(r.get(0x200), 0x007Fu);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(static_cast<u16>(kACopy | 0x4000), 0x000A, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFF80u);
    CHECK_EQ(r.get(0x200), 0x00FFu);
    // The last word mask takes the second edge away.
    r.blitter.write_word(Blitter::BLTALWM, 0x00F0);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(static_cast<u16>(kACopy | 0x4000), 0x0012, 2, 1);
    CHECK_EQ(r.get(0x202), 0xFF80u);
    CHECK_EQ(r.get(0x200), 0xFFFFu);
}

// FCI alone is no fill and leaves a plain copy.
void fci_alone_is_a_plain_copy() {
    Rig r;
    r.put(0x100, 0x1234);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0x0004, 1, 1);
    CHECK_EQ(r.get(0x200), 0x1234u);
}

// HRM Table 6-3's eight octants, each a line of 6 pixels, a major step of
// 5 and a minor one of 2, across the plane's middle word boundary. The
// pointers end one step past the last pixel; B's never moves.
void lines_draw_in_every_octant() {
    struct Case {
        Line line;
        Words words;
        u32 end;
    };
    const Case cases[] = {
        // SUD: right, sometimes down, (13,2) to (18,4).
        {{0xDBCA, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182},
         {{0x1008, 0x0006}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1012, 0x6000}},
         0x1012},
        // SUD SUL: right, sometimes up, (13,6) to (18,4).
        {{0xDBCA, 0x0059, 0xFFFE, -12, 8, 0x1018, 0x0182},
         {{0x1012, 0x6000}, {0x1014, 0x0001}, {0x1016, 0x8000}, {0x1018, 0x0006}},
         0x1012},
        // SUD AUL: left, sometimes down, (18,2) to (13,4).
        {{0x2BCA, 0x0055, 0xFFFE, -12, 8, 0x100A, 0x0182},
         {{0x100A, 0x6000}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1010, 0x0006}},
         0x1010},
        // SUD SUL AUL: left, sometimes up, (18,6) to (13,4).
        {{0x2BCA, 0x005D, 0xFFFE, -12, 8, 0x101A, 0x0182},
         {{0x1010, 0x0006}, {0x1014, 0x0001}, {0x1016, 0x8000}, {0x101A, 0x6000}},
         0x1010},
        // None: down, sometimes right, (15,2) to (17,7).
        {{0xFBCA, 0x0041, 0xFFFE, -12, 8, 0x1008, 0x0182},
         {{0x1008, 0x0001}, {0x100C, 0x0001}, {0x1012, 0x8000}, {0x1016, 0x8000},
          {0x101A, 0x4000}, {0x101E, 0x4000}},
         0x1022},
        // AUL: up, sometimes right, (15,7) to (17,2).
        {{0xFBCA, 0x0045, 0xFFFE, -12, 8, 0x101C, 0x0182},
         {{0x100A, 0x4000}, {0x100E, 0x4000}, {0x1012, 0x8000}, {0x1016, 0x8000},
          {0x1018, 0x0001}, {0x101C, 0x0001}},
         0x1006},
        // SUL: down, sometimes left, (16,2) to (14,7).
        {{0x0BCA, 0x0049, 0xFFFE, -12, 8, 0x100A, 0x0182},
         {{0x100A, 0x8000}, {0x100E, 0x8000}, {0x1010, 0x0001}, {0x1014, 0x0001},
          {0x1018, 0x0002}, {0x101C, 0x0002}},
         0x1020},
        // SUL AUL: up, sometimes left, (16,7) to (14,2).
        {{0x0BCA, 0x004D, 0xFFFE, -12, 8, 0x101E, 0x0182},
         {{0x1008, 0x0002}, {0x100C, 0x0002}, {0x1010, 0x0001}, {0x1014, 0x0001},
          {0x101A, 0x8000}, {0x101E, 0x8000}},
         0x1004},
    };
    for (const Case& c : cases) {
        Rig r;
        r.line_setup();
        r.set_pointer(Blitter::BLTBPTH, 0x900);
        r.draw(c.line);
        r.expect_plane(c.words);
        CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), c.end);
        CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), c.end);
        CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH) & 0xFFFFu, 0x0006u);
        CHECK_EQ(r.blitter.pointer(Blitter::BLTBPTH), 0x900u);
        CHECK(!r.blitter.zero());
        CHECK(!r.blitter.busy());
        // A line's words are no rectangle: the shadow keeps none of them.
        CHECK_EQ(r.blitter.writes(bltsize_of(c.line.size)).words, 0u);
    }
}

// SIGN decides the first step, whatever BLTAPTL holds: (0,0) to (4,2) with
// BLTAPTL 0 steps down at once, and with SIGN set wrongly a pixel later.
void sign_decides_the_first_step() {
    const Line line{0x0BCA, 0x0011, 0x0000, -8, 8, 0x1000, 0x0142};
    Rig r;
    r.line_setup();
    r.draw(line);
    r.expect_plane({{0x1000, 0x8000}, {0x1004, 0x6000}, {0x1008, 0x1800}});
    Rig s;
    s.line_setup();
    s.draw(Line{0x0BCA, 0x0051, 0x0000, -8, 8, 0x1000, 0x0142});
    s.expect_plane({{0x1000, 0xC000}, {0x1004, 0x2000}, {0x1008, 0x1800}});
    CHECK_EQ(s.blitter.pointer(Blitter::BLTCPTH), 0x100Cu);
}

// The first pixel goes where BLTDPT points, every later one to the word C
// read for it: a spare word in BLTDPT leaves the first pixel out.
void the_first_pixel_goes_to_bltdpt() {
    Rig r;
    std::vector<std::pair<u32, u32>> told;
    r.blitter.set_written_hook(
        [](void* ctx, u32 address, u32 bytes) {
            static_cast<std::vector<std::pair<u32, u32>>*>(ctx)->push_back({address, bytes});
        },
        &told);
    r.line_setup();
    // Straight down from (5,0) to (5,3).
    r.draw(Line{0x5BCA, 0x0041, 0xFFFA, -12, 0, 0x1000, 0x0102}, 0x800);
    CHECK_EQ(r.get(0x800), 0x0400u);
    r.expect_plane({{0x1004, 0x0400}, {0x1008, 0x0400}, {0x100C, 0x0400}});
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x1010u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x1010u);
    CHECK((told ==
           std::vector<std::pair<u32, u32>>{{0x800, 2}, {0x1004, 2}, {0x1008, 2}, {0x100C, 2}}));
}

// Pixels in a row that share a word are told of once.
void a_lines_words_are_told_of_once_each() {
    Rig r;
    std::vector<std::pair<u32, u32>> told;
    r.blitter.set_written_hook(
        [](void* ctx, u32 address, u32 bytes) {
            static_cast<std::vector<std::pair<u32, u32>>*>(ctx)->push_back({address, bytes});
        },
        &told);
    r.line_setup();
    r.draw(Line{0xDBCA, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182});
    CHECK((told ==
           std::vector<std::pair<u32, u32>>{{0x1008, 2}, {0x100C, 2}, {0x100E, 2}, {0x1012, 2}}));
}

// SING draws the first pixel of each row only: (2,1) to (12,4).
void sing_draws_one_pixel_a_row() {
    Rig r;
    r.line_setup();
    r.draw(Line{0x2BCA, 0x0051, 0xFFF8, -28, 12, 0x1004, 0x02C2});
    r.expect_plane({{0x1004, 0x3000}, {0x1008, 0x0E00}, {0x100C, 0x01E0}, {0x1010, 0x0018}});
    Rig s;
    s.line_setup();
    s.draw(Line{0x2BCA, 0x0053, 0xFFF8, -28, 12, 0x1004, 0x02C2});
    s.expect_plane({{0x1004, 0x2000}, {0x1008, 0x0800}, {0x100C, 0x0100}, {0x1010, 0x0010}});
    CHECK_EQ(s.blitter.pointer(Blitter::BLTCPTH), 0x1010u);
    // A line that steps a row every pixel draws them all.
    Rig v;
    v.line_setup();
    v.draw(Line{0xFBCA, 0x0043, 0xFFFE, -12, 8, 0x1008, 0x0182});
    v.expect_plane({{0x1008, 0x0001}, {0x100C, 0x0001}, {0x1012, 0x8000}, {0x1016, 0x8000},
                    {0x101A, 0x4000}, {0x101E, 0x4000}});
}

// The texture: bit BSH of BLTBDAT for the first pixel, then one bit lower
// a pixel, from bit 0 round to bit 15. (0,0) to (15,0).
void the_texture_runs_down_from_bsh() {
    const auto textured = [](u16 texture, u16 con1) {
        Rig r;
        r.line_setup(texture);
        r.draw(Line{0x0BCA, con1, 0xFFE2, -60, 0, 0x1000, 0x0402});
        CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x1002u);
        return r.get(0x1000);
    };
    CHECK_EQ(textured(0xF0F0, 0xF051), 0xF0F0u);
    CHECK_EQ(textured(0xFF00, 0xB051), 0xF00Fu);
    CHECK_EQ(textured(0xFF00, 0x0051), 0x7F80u);
    // (8,0) to (23,0) across two words.
    Rig r;
    r.line_setup(0xF0F0);
    r.draw(Line{0x8BCA, 0xF051, 0xFFE2, -60, 0, 0x1000, 0x0402});
    r.expect_plane({{0x1000, 0x00F0}, {0x1002, 0xF000}});
}

// The pointers, ASH, BSH and SIGN stay as the line leaves them: a second
// BLTSIZE draws on as one longer line would. (1,0) to (21,7), 21 pixels,
// split after 9, where SIGN is clear, ASH 10 and BSH 6.
void a_second_bltsize_draws_the_line_on() {
    const Line line{0x1BCA, 0xF051, 0xFFF4, -52, 28, 0x1000, 0x0542};
    const Words words{{0x1000, 0x6000}, {0x1004, 0x1000}, {0x1008, 0x0200},
                      {0x100C, 0x0060}, {0x1016, 0x8000}, {0x101A, 0x7000}};
    Rig whole;
    whole.line_setup(0xE4C1);
    whole.draw(line);
    whole.expect_plane(words);
    Rig parts;
    parts.line_setup(0xE4C1);
    parts.draw(Line{0x1BCA, 0xF051, 0xFFF4, -52, 28, 0x1000, 0x0242});
    parts.blitter.write_word(Blitter::BLTSIZE, 0x0302);
    parts.expect_plane(words);
    for (Rig* r : {&whole, &parts}) {
        CHECK_EQ(r->blitter.pointer(Blitter::BLTCPTH), 0x101Eu);
        CHECK_EQ(r->blitter.pointer(Blitter::BLTDPTH), 0x101Eu);
        CHECK_EQ(r->blitter.pointer(Blitter::BLTAPTH) & 0xFFFFu, 0x0010u);
    }
}

// The exclusive-or minterm draws over a set pixel by clearing it, and the
// same line again leaves the plane as it was.
void an_exclusive_or_line_drawn_twice_undoes_itself() {
    const Line line{0xDB4A, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182};
    Rig r;
    r.line_setup();
    r.put(0x1008, 0x0004);
    r.draw(line);
    r.expect_plane({{0x1008, 0x0002}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1012, 0x6000}});
    r.draw(line);
    r.expect_plane({{0x1008, 0x0004}});
}

// BZERO looks at every word D writes, C's bits too: minterm ~AC.
void bzero_follows_a_lines_words() {
    const Line line{0xDB0A, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182};
    Rig r;
    r.line_setup();
    r.draw(line);
    CHECK(r.blitter.zero());
    r.expect_plane({});
    r.put(0x100C, 0x0100);
    r.draw(line);
    CHECK(!r.blitter.zero());
    r.expect_plane({{0x100C, 0x0100}});
}

// A height of 0 is 1024 pixels, 4 colour clocks each.
void a_line_of_height_zero_is_1024_pixels() {
    Rig r;
    r.line_setup();
    r.set_modulo(Blitter::BLTCMOD, 2);
    r.draw(Line{0x0BCA, 0x0041, 0xFFFE, 0, 0, 0x2000, 0x0002});
    for (u32 at = 0x2000; at < 0x2800; at += 2) {
        CHECK_EQ(r.get(at), 0x8000u);
    }
    CHECK_EQ(r.get(0x2800), 0u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x2800u);
    CHECK_EQ(r.blitter.cycles(), 4096u);
}

void a_one_pixel_line_draws_its_first_pixel() {
    Rig r;
    r.line_setup();
    r.draw(Line{0xDBCA, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0042});
    r.expect_plane({{0x1008, 0x0004}});
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x1008u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH) & 0xFFFFu, 0x0006u);
    CHECK_EQ(r.blitter.cycles(), 4u);
}

// Past the end of chip memory C reads 0 and D reaches nothing; the
// pointer moves on. (0,0) to (19,0) from the last word.
void a_line_past_chip_memory_reaches_nothing() {
    Rig r;
    r.line_setup();
    r.draw(Line{0x0BCA, 0x0051, 0xFFDA, -76, 0, 0xFFFE, 0x0502});
    CHECK_EQ(r.get(0xFFFE), 0xFFFFu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x10000u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x10000u);
}

// A line routine sets the pixel, the texture, the masks and the modulos
// once: lines leave them, and an area blit after them finds them too.
void a_line_leaves_the_data_registers_and_masks() {
    Rig r;
    r.line_setup();
    r.draw(Line{0xDBCA, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182});
    r.draw(Line{0xFBCA, 0x0041, 0xFFFE, -12, 8, 0x1008, 0x0182});
    r.expect_plane({{0x1008, 0x0007}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1012, 0xE000},
                    {0x1016, 0x8000}, {0x101A, 0x4000}, {0x101E, 0x4000}});
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(0x01F0, 0, 1, 1);  // D enabled, minterm A: BLTADAT
    CHECK_EQ(r.get(0x200), 0x8000u);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.run(0x01CC, 0, 1, 1);  // minterm B: BLTBDAT as written
    CHECK_EQ(r.get(0x202), 0xFFFFu);
}

// A fill the copper starts runs whole rows a call, with its writes and time.
void a_started_fill_runs_rows_like_a_whole_one() {
    Rig r;
    r.put(0x100, 0x8000);
    r.put(0x102, 0x0001);
    r.set_pointer(Blitter::BLTAPTH, 0x102);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    r.blitter.write_word(Blitter::BLTCON1, 0x0012);
    const u16 size = static_cast<u16>((2 << 6) | 1);
    CHECK(r.blitter.start(bltsize_of(size)));
    const BlitWrites writes = r.blitter.writes(bltsize_of(size));
    CHECK_EQ(writes.first, 0x202u);
    CHECK_EQ(writes.words, 1u);
    CHECK_EQ(writes.rows, 2u);
    CHECK_EQ(writes.step, 2);
    CHECK(writes.descending);
    CHECK_EQ(writes.cycles, 2u);
    CHECK_EQ(r.blitter.cycles(), 4u);
    u32 budget = 1;
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(r.get(0x202), 0xFFFFu);
    CHECK_EQ(r.get(0x200), 0u);
    CHECK(r.blitter.busy());
    budget = 1;
    CHECK(r.blitter.run(budget));
    CHECK_EQ(r.get(0x200), 0x8000u);
    CHECK(!r.blitter.busy());
    CHECK(!r.blitter.zero());
}

// A disabled A takes BLTADAT through its masks and its shift, as a fetched
// word would go.
void disabled_a_masks_and_shifts_its_data_register() {
    Rig r;
    r.set_pointer(Blitter::BLTAPTH, 0x800);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTADAT, 0xFFFF);
    r.blitter.write_word(Blitter::BLTAFWM, 0x0FFF);
    r.blitter.write_word(Blitter::BLTALWM, 0xFFF0);
    r.run(0x41F0, 0, 2, 1);  // ASH 4, D enabled, minterm A
    // $0FFF shifted right 4 is $00FF; $FFF0 takes $FFF from the carry.
    CHECK_EQ(r.get(0x200), 0x00FFu);
    CHECK_EQ(r.get(0x202), 0xFFFFu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x800u);
}

// A disabled B takes BLTBDAT shifted as it was written, with zeros shifted
// in rather than the word written before.
void disabled_b_shifts_its_data_register_as_written() {
    Rig r;
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON1, 0x4000);  // BSH 4
    r.blitter.write_word(Blitter::BLTBDAT, 0x1234);
    r.blitter.write_word(Blitter::BLTBDAT, 0xABCD);
    r.run(0x01CC, 0x4000, 2, 1);  // D enabled, minterm B
    CHECK_EQ(r.get(0x200), 0x0ABCu);
    CHECK_EQ(r.get(0x202), 0x0ABCu);
}

// The shift of a write is BLTCON1's then, and descending shifts left.
void disabled_b_keeps_the_shift_of_its_write() {
    Rig r;
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON1, 0x4000);  // BSH 4
    r.blitter.write_word(Blitter::BLTBDAT, 0xF0F0);
    r.run(0x01CC, 0x8000, 1, 1);  // BSH 8 now, minterm B
    CHECK_EQ(r.get(0x200), 0x0F0Fu);
    r.set_pointer(Blitter::BLTDPTH, 0x202);
    r.blitter.write_word(Blitter::BLTCON1, 0x4002);  // BSH 4, descending
    r.blitter.write_word(Blitter::BLTBDAT, 0xABCD);
    r.run(0x01CC, 0x4002, 1, 1);
    CHECK_EQ(r.get(0x202), 0xBCD0u);
}

// A one word column masked by a B of all ones, shifted as A is, written
// again before each blit: every blit takes only the bits right of the
// shift from A and keeps C's left of it, as when the first one ran.
void a_shifted_b_mask_is_the_same_for_every_blit() {
    Rig r;
    for (u32 i = 0; i < 3; ++i) {
        r.put(0x100 + 2 * i, 0xFFFF);
        r.put(0x200 + 2 * i, 0x0000);
    }
    for (u32 i = 0; i < 3; ++i) {
        r.blitter.write_word(Blitter::BLTCON0, 0x6BE2);  // ASH 6, A C D, B ? A : C
        r.blitter.write_word(Blitter::BLTCON1, 0x6000);  // BSH 6
        r.blitter.write_word(Blitter::BLTBDAT, 0xFFFF);
        r.set_pointer(Blitter::BLTAPTH, 0x100 + 2 * i);
        r.set_pointer(Blitter::BLTCPTH, 0x200 + 2 * i);
        r.set_pointer(Blitter::BLTDPTH, 0x200 + 2 * i);
        r.blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((1 << 6) | 1));
        CHECK_EQ(r.get(0x200 + 2 * i), 0x03FFu);
    }
}

// A C fetch outside chip memory reads zero, not BLTCDAT.
void a_c_fetch_outside_chip_memory_reads_zero() {
    Rig r;
    r.put(0x200, 0xFFFF);
    r.blitter.write_word(Blitter::BLTCDAT, 0xFFFF);
    r.set_pointer(Blitter::BLTCPTH, 0x20000);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(0x03AA, 0, 1, 1);  // C and D enabled, minterm C
    CHECK_EQ(r.get(0x200), 0u);
    CHECK(r.blitter.zero());
}

// A blit started runs a number of whole rows at a time, as far as the
// budget's words reach, and ends as a whole one would.
// Each row stored is told of, by its lowest address, whichever way it runs.
void the_rows_written_are_told_of() {
    Rig r;
    std::vector<std::pair<u32, u32>> told;
    r.blitter.set_written_hook(
        [](void* ctx, u32 address, u32 bytes) {
            static_cast<std::vector<std::pair<u32, u32>>*>(ctx)->push_back({address, bytes});
        },
        &told);
    r.set_pointer(Blitter::BLTDPTH, 0x300);
    r.set_modulo(Blitter::BLTDMOD, 4);
    r.run(kClear, 0, 2, 2);
    CHECK((told == std::vector<std::pair<u32, u32>>{{0x300, 4}, {0x308, 4}}));
    told.clear();
    r.set_pointer(Blitter::BLTDPTH, 0x30A);
    r.run(kClear, 0x0002, 2, 2);
    CHECK((told == std::vector<std::pair<u32, u32>>{{0x308, 4}, {0x300, 4}}));
}

// With a wrap set, a pointer past it reaches what lies that much lower.
void pointers_wrap_where_told_to() {
    Rig r;
    r.put(0x100, 0xBEEF);
    r.set_pointer(Blitter::BLTAPTH, 0x200100);
    r.set_pointer(Blitter::BLTDPTH, 0x400200);
    r.run(kACopy, 0, 1, 1);
    CHECK_EQ(r.get(0x200), 0u);
    r.blitter.set_wrap(0x200000);
    r.set_pointer(Blitter::BLTAPTH, 0x200100);
    r.set_pointer(Blitter::BLTDPTH, 0x400200);
    r.run(kACopy, 0, 1, 1);
    CHECK_EQ(r.get(0x200), 0xBEEFu);
    // Where a blit will write is told as wrapped too.
    r.set_pointer(Blitter::BLTDPTH, 0x400200);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    CHECK_EQ(r.blitter.writes(bltsize_of(0x0041)).first, 0x200u);
}

void a_started_blit_runs_rows_within_its_budget() {
    Rig r;
    for (u32 i = 0; i < 32; ++i) {
        r.put(0x100 + i * 2, static_cast<u16>(0x1000 + i));
    }
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x400);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.start(bltsize_of(static_cast<u16>((8 << 6) | 4))));
    CHECK(r.blitter.busy());
    CHECK_EQ(r.get(0x400), 0u);

    u32 budget = 10;
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(budget, 2u);
    CHECK(r.blitter.busy());
    CHECK_EQ(r.get(0x40E), 0x1007u);
    CHECK_EQ(r.get(0x410), 0u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), 0x110u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x410u);

    // Too few words for a row run nothing.
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(budget, 2u);
    CHECK_EQ(r.get(0x410), 0u);

    u32 more = 100;
    CHECK(r.blitter.run(more));
    CHECK_EQ(more, 76u);
    CHECK(!r.blitter.busy());
    for (u32 i = 0; i < 32; ++i) {
        CHECK_EQ(r.get(0x400 + i * 2), 0x1000u + i);
    }
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x440u);
    CHECK(!r.blitter.zero());
    CHECK(!r.blitter.run(more));
}

// A run that comes in while a BLTSIZE write runs its blit, as a tick on
// the same processor would, runs nothing: a fill in place run twice over
// its own rows would come out striped.
void a_run_during_a_bltsize_write_leaves_the_rows_to_it() {
    Rig r;
    for (u32 row = 0; row < 4; ++row) {
        r.put(0x100 + row * 2, 0xAAAA);
    }
    struct Nested {
        Blitter* blitter;
        u32 rows;
        bool ran;
    } nested{&r.blitter, 0, false};
    r.blitter.set_written_hook(
        [](void* ctx, u32, u32) {
            auto& n = *static_cast<Nested*>(ctx);
            if (++n.rows == 2) {
                u32 budget = 100;
                n.ran = n.blitter->run(budget) || budget != 100;
            }
        },
        &nested);
    r.set_pointer(Blitter::BLTAPTH, 0x106);
    r.set_pointer(Blitter::BLTDPTH, 0x106);
    r.run(kACopy, 0x0012, 1, 4);
    CHECK(!nested.ran);
    CHECK_EQ(nested.rows, 4u);
    CHECK(!r.blitter.busy());
    for (u32 row = 0; row < 4; ++row) {
        CHECK_EQ(r.get(0x100 + row * 2), 0x6666u);
    }
    // Once the write is done, a run is a run again.
    CHECK(r.blitter.start(bltsize_of(static_cast<u16>((1 << 6) | 1))));
    u32 budget = 10;
    CHECK(r.blitter.run(budget));
}

// The shifters carry across the parts of a blit as across its rows.
void a_blit_in_parts_carries_its_shift_across_them() {
    Rig r;
    r.put(0x100, 0x0001);
    r.put(0x102, 0x0000);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON0, static_cast<u16>(kACopy | 0x1000));
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.start(bltsize_of(static_cast<u16>((2 << 6) | 1))));
    u32 one = 1;
    CHECK(!r.blitter.run(one));
    u32 another = 1;
    CHECK(r.blitter.run(another));
    CHECK_EQ(r.get(0x200), 0u);
    CHECK_EQ(r.get(0x202), 0x8000u);
}

// A line the copper starts runs whole pixels, two words of the budget
// each, and ends as a whole one would.
void a_started_line_runs_two_words_a_pixel() {
    Rig r;
    r.line_setup();
    const Line line{0xDBCA, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182};
    r.load(line, line.cpt);
    CHECK(r.blitter.start(bltsize_of(line.size)));
    CHECK(r.blitter.busy());
    CHECK_EQ(r.blitter.cycles(), 24u);
    u32 budget = 5;
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(budget, 1u);
    r.expect_plane({{0x1008, 0x0006}});
    CHECK_EQ(r.blitter.pointer(Blitter::BLTCPTH), 0x100Cu);
    CHECK(r.blitter.busy());
    u32 more = 100;
    CHECK(r.blitter.run(more));
    CHECK_EQ(more, 92u);
    r.expect_plane({{0x1008, 0x0006}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1012, 0x6000}});
    CHECK(!r.blitter.busy());
    CHECK(!r.blitter.zero());
    CHECK(!r.blitter.run(more));
}

// A row's pixel, drawn in one run, still counts in the next.
void a_started_single_line_keeps_its_row_across_runs() {
    Rig r;
    r.line_setup();
    const Line line{0x2BCA, 0x0053, 0xFFF8, -28, 12, 0x1004, 0x02C2};
    r.load(line, line.cpt);
    CHECK(r.blitter.start(bltsize_of(line.size)));
    for (u32 pixel = 0; pixel < 11; ++pixel) {
        u32 budget = 2;
        CHECK_EQ(r.blitter.run(budget), pixel == 10);
        CHECK_EQ(budget, 0u);
    }
    r.expect_plane({{0x1004, 0x2000}, {0x1008, 0x0800}, {0x100C, 0x0100}, {0x1010, 0x0010}});
}

// A BLTSIZE value's width and height, a field of 0 being the largest.
void bltsize_gives_words_and_rows() {
    CHECK((bltsize_of(static_cast<u16>((20 << 6) | 21)) == BlitSize{21, 20}));
    CHECK((bltsize_of(0) == BlitSize{64, 1024}));
    CHECK((bltsize_of(1) == BlitSize{1, 1024}));
    CHECK((bltsize_of(1 << 6) == BlitSize{64, 1}));
}

// An ECS Agnus's BLTSIZV holds the height and BLTSIZH starts the blit with
// it: 1100 rows of one word, more than BLTSIZE can ask for.
void bltsizh_starts_a_blit_of_bltsizv_rows() {
    Rig r;
    for (u32 at = 0x1000; at < 0x1900; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x1000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, kClear);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(!r.blitter.write_word(Blitter::BLTSIZV, 1100));
    CHECK_EQ(r.get(0x1000), 0xFFFFu);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 1));
    CHECK_EQ(r.get(0x1000), 0u);
    CHECK_EQ(r.get(0x1000 + 1099 * 2), 0u);
    CHECK_EQ(r.get(0x1000 + 1100 * 2), 0xFFFFu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x1000u + 1100 * 2);
    // D alone: 2 cycles a word.
    CHECK_EQ(r.blitter.cycles(), 2200u);
    CHECK(r.blitter.zero());
}

// Fields of 0 are the largest; the bits above each field are not part of it.
void the_big_size_registers_take_their_largest_at_0() {
    Rig r;
    r.blitter.write_word(Blitter::BLTSIZV, 0);
    CHECK((r.blitter.size_of(Blitter::BLTSIZH, 0) == BlitSize{2048, 32768}));
    r.blitter.write_word(Blitter::BLTSIZV, 0x8005);
    CHECK((r.blitter.size_of(Blitter::BLTSIZH, 0xF801) == BlitSize{1, 5}));
    CHECK((r.blitter.size_of(Blitter::BLTSIZE, 0) == BlitSize{64, 1024}));
}

// BLTSIZE sets the height a later BLTSIZH alone starts its blit with.
void bltsize_sets_the_height_for_bltsizh() {
    Rig r;
    for (u32 at = 0x2000; at < 0x2010; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x1000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.run(kClear, 0, 1, 3);
    r.set_pointer(Blitter::BLTDPTH, 0x2000);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 2));
    CHECK_EQ(r.get(0x200A), 0u);
    CHECK_EQ(r.get(0x200C), 0xFFFFu);
}

// BLTCON0L writes the minterm alone: with A's channel kept, minterm $0F
// gives not A. All of the word would turn A off, none of it copy A.
void bltcon0l_writes_the_minterm_alone() {
    Rig r;
    r.put(0x100, 0x1234);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    r.blitter.write_word(Blitter::BLTCON0L, 0xA50F);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    r.blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((1 << 6) | 1));
    CHECK_EQ(r.get(0x200), 0xEDCBu);
}

// A line takes its length from BLTSIZV when BLTSIZH starts it.
void a_line_takes_its_length_from_bltsizv() {
    const Line line{0x0BCA, 0x0011, 0x0000, -8, 8, 0x1000, 0x0142};
    Rig r;
    r.line_setup();
    r.load(line, line.cpt);
    r.blitter.write_word(Blitter::BLTSIZV, 5);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 2));
    r.expect_plane({{0x1000, 0x8000}, {0x1004, 0x6000}, {0x1008, 0x1800}});
    CHECK_EQ(r.blitter.cycles(), 20u);
}

// A started big blit runs whole rows within its budget, and a row of 2048
// words runs only on a budget that holds all of it.
void a_started_big_blit_runs_rows_within_its_budget() {
    Rig r;
    for (u32 at = 0x1000; at < 0x2000; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x1000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, kClear);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    const BlitWrites writes = r.blitter.writes(BlitSize{1, 1100});
    CHECK_EQ(writes.words, 1u);
    CHECK_EQ(writes.rows, 1100u);
    CHECK_EQ(writes.step, 2);
    CHECK(r.blitter.start(BlitSize{1, 1100}));
    u32 budget = 1000;
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(budget, 0u);
    CHECK_EQ(r.get(0x1000 + 999 * 2), 0u);
    CHECK_EQ(r.get(0x1000 + 1000 * 2), 0xFFFFu);
    u32 more = 200;
    CHECK(r.blitter.run(more));
    CHECK_EQ(more, 100u);
    CHECK_EQ(r.get(0x1000 + 1099 * 2), 0u);

    for (u32 at = 0x1000; at < 0x2000; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x1000);
    CHECK(r.blitter.start(BlitSize{2048, 1}));
    u32 short_of_a_row = 2047;
    CHECK(!r.blitter.run(short_of_a_row));
    CHECK_EQ(short_of_a_row, 2047u);
    CHECK_EQ(r.get(0x1000), 0xFFFFu);
    u32 a_row = 2048;
    CHECK(r.blitter.run(a_row));
    CHECK_EQ(r.get(0x1FFE), 0u);
}

// Every minterm gives its bit for each value of A, B and C, all sixteen
// bits at a time as the old one did a bit at a time.
void every_minterm_gives_its_bit_for_each_a_b_and_c() {
    const u16 triples[4][3] = {
        {0xF0F0, 0xCCCC, 0xAAAA},
        {0x1234, 0xABCD, 0x5A5A},
        {0xFFFF, 0x0000, 0x8001},
        {0x0F0F, 0x3333, 0x5555},
    };
    for (u32 t = 0; t < 4; ++t) {
        Rig r;
        const u16 a = triples[t][0];
        const u16 b = triples[t][1];
        const u16 c = triples[t][2];
        r.put(0x100, a);
        r.put(0x102, b);
        r.put(0x104, c);
        for (u32 minterm = 0; minterm < 256; ++minterm) {
            r.set_pointer(Blitter::BLTAPTH, 0x100);
            r.set_pointer(Blitter::BLTBPTH, 0x102);
            r.set_pointer(Blitter::BLTCPTH, 0x104);
            r.set_pointer(Blitter::BLTDPTH, 0x200);
            r.run(static_cast<u16>(0x0F00 | minterm), 0, 1, 1);
            CHECK_EQ(r.get(0x200), by_bits(minterm, a, b, c));
            CHECK_EQ(r.blitter.zero(), r.get(0x200) == 0);
            if (t == 0) {
                CHECK_EQ(r.get(0x200), minterm * 0x0101u);
            }
        }
    }
}

// A processor's write runs a big blit as far as the largest BLTSIZE asks,
// 65536 words, and leaves the rows left to run.
void a_write_runs_a_big_blit_as_far_as_the_largest_bltsize() {
    Rig r(0x40000);
    for (u32 at = 0x10000; at < 0x31002; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x10000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, kClear);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    r.blitter.write_word(Blitter::BLTSIZV, 33);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 0));
    CHECK(r.blitter.busy());
    CHECK(!r.blitter.zero());
    CHECK_EQ(r.get(0x2FFFE), 0u);
    CHECK_EQ(r.get(0x30000), 0xFFFFu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x30000u);
    CHECK_EQ(r.blitter.cycles(), 135168u);
    u32 short_of_a_row = 2047;
    CHECK(!r.blitter.run(short_of_a_row));
    CHECK_EQ(short_of_a_row, 2047u);
    CHECK(r.blitter.busy());
    u32 budget = 4096;
    CHECK(r.blitter.run(budget));
    CHECK_EQ(budget, 2048u);
    CHECK(!r.blitter.busy());
    CHECK(r.blitter.zero());
    CHECK_EQ(r.get(0x30FFE), 0u);
    CHECK_EQ(r.get(0x31000), 0xFFFFu);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x31000u);

    // The exact fit: 32 rows of 2048 words end with the write.
    for (u32 at = 0x10000; at < 0x31002; at += 2) {
        r.put(at, 0);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x10000);
    r.blitter.write_word(Blitter::BLTCON0, 0x01FF);
    r.blitter.write_word(Blitter::BLTSIZV, 32);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 0));
    CHECK(!r.blitter.busy());
    CHECK(!r.blitter.zero());
    CHECK_EQ(r.get(0x10000), 0xFFFFu);
    CHECK_EQ(r.get(0x2FFFE), 0xFFFFu);
    CHECK_EQ(r.get(0x30000), 0u);
}

// The largest BLTSIZE blit and the largest line both end with their write.
void a_write_ends_the_largest_bltsize_blit_and_line() {
    Rig r(0x40000);
    r.set_pointer(Blitter::BLTDPTH, 0x10000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, 0x01FF);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.write_word(Blitter::BLTSIZE, 0));
    CHECK(!r.blitter.busy());
    CHECK_EQ(r.get(0x10000), 0xFFFFu);
    CHECK_EQ(r.get(0x2FFFE), 0xFFFFu);
    CHECK_EQ(r.get(0x30000), 0u);
    CHECK_EQ(r.blitter.cycles(), 131072u);

    r.line_setup();
    const Line line{0x0BCA, 0x0011, 0x0000, -8, 8, 0x1000, 0x0142};
    r.load(line, line.cpt);
    r.blitter.write_word(Blitter::BLTSIZV, 0);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 2));
    CHECK(!r.blitter.busy());
    CHECK_EQ(r.blitter.cycles(), 131072u);
}

// A processor's write takes the place of a blit still running, dropping the
// rows that blit had left.
void a_write_takes_the_place_of_a_started_blit() {
    Rig r;
    for (u32 at = 0x1000; at < 0x1900; at += 2) {
        r.put(at, 0xFFFF);
    }
    r.set_pointer(Blitter::BLTDPTH, 0x1000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, kClear);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.start(BlitSize{1, 1100}));
    u32 budget = 100;
    CHECK(!r.blitter.run(budget));
    CHECK(r.blitter.busy());
    CHECK_EQ(r.get(0x10C6), 0u);
    CHECK_EQ(r.get(0x10C8), 0xFFFFu);
    r.set_pointer(Blitter::BLTDPTH, 0x1800);
    CHECK(r.blitter.write_word(Blitter::BLTSIZE, (2 << 6) | 1));
    CHECK(!r.blitter.busy());
    CHECK_EQ(r.get(0x1800), 0u);
    CHECK_EQ(r.get(0x1802), 0u);
    CHECK_EQ(r.get(0x1804), 0xFFFFu);
    CHECK_EQ(r.get(0x10C8), 0xFFFFu);
    u32 more = 2000;
    CHECK(!r.blitter.run(more));
    CHECK_EQ(more, 2000u);
}

// A tick's run during a write leaves the rows to the write: an in-place
// exclusive fill comes out as one done without it.
void a_run_during_a_writes_blit_leaves_its_rows_alone() {
    const auto fill = [](Rig& r) {
        const u16 edges[] = {0x8000, 0x0000, 0x0004, 0x8000, 0x0010, 0x0001};
        for (u32 i = 0; i < 6; ++i) {
            r.put(0x100 + i * 2, edges[i]);
        }
        r.set_pointer(Blitter::BLTAPTH, 0x10A);
        r.set_pointer(Blitter::BLTDPTH, 0x10A);
        r.run(kACopy, 0x0012, 2, 3);
    };
    Rig reference;
    fill(reference);
    Rig r;
    NestedRun nested{&r.blitter};
    r.blitter.set_written_hook(run_nested, &nested);
    fill(r);
    CHECK(nested.ran);
    CHECK(!nested.ended);
    CHECK_EQ(nested.budget, 4096u);
    CHECK(!r.blitter.busy());
    for (u32 at = 0x100; at < 0x10C; at += 2) {
        CHECK_EQ(r.get(at), reference.get(at));
    }
}

// The same through a line: an exclusive-or line draws its pixels once.
void a_run_during_a_writes_line_leaves_its_pixels_alone() {
    const Line line{0xDB4A, 0x0051, 0xFFFE, -12, 8, 0x1008, 0x0182};
    const auto draw = [&](Rig& r) {
        r.line_setup();
        r.put(0x1008, 0x0004);
        r.draw(line);
    };
    Rig reference;
    draw(reference);
    Rig r;
    NestedRun nested{&r.blitter};
    r.blitter.set_written_hook(run_nested, &nested);
    draw(r);
    CHECK(nested.ran);
    CHECK(!nested.ended);
    CHECK_EQ(nested.budget, 4096u);
    CHECK(!r.blitter.busy());
    for (u32 at = kPlane; at < kPlaneEnd; at += 2) {
        CHECK_EQ(r.get(at), reference.get(at));
    }
    r.expect_plane({{0x1008, 0x0002}, {0x100C, 0x0001}, {0x100E, 0x8000}, {0x1012, 0x6000}});
}

// A descending fill and a plain copy still match the reference without a
// hook.
void a_descending_fill_and_a_plain_copy_match_the_reference() {
    const auto fill = [](Rig& r) {
        r.put(0x102, 0x0001);
        r.put(0x100, 0x8000);
        r.set_pointer(Blitter::BLTAPTH, 0x102);
        r.set_pointer(Blitter::BLTDPTH, 0x202);
        r.run(kACopy, 0x0012, 2, 1);
    };
    Rig fill_reference;
    fill(fill_reference);
    Rig filled;
    fill(filled);
    for (u32 at = 0x200; at < 0x204; at += 2) {
        CHECK_EQ(filled.get(at), fill_reference.get(at));
    }
    const auto copy = [](Rig& r) {
        r.put(0x100, 0x1111);
        r.put(0x102, 0x2222);
        r.set_pointer(Blitter::BLTAPTH, 0x100);
        r.set_pointer(Blitter::BLTDPTH, 0x300);
        r.run(kACopy, 0, 2, 1);
    };
    Rig copy_reference;
    copy(copy_reference);
    Rig copied;
    copy(copied);
    for (u32 at = 0x300; at < 0x304; at += 2) {
        CHECK_EQ(copied.get(at), copy_reference.get(at));
    }
}

// A run after a write ended has no rows to take: false, and nothing moves.
void a_run_after_a_write_ended_changes_nothing() {
    Rig r;
    r.put(0x100, 0x1234);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0, 1, 1);
    CHECK(!r.blitter.busy());
    const u32 apt = r.blitter.pointer(Blitter::BLTAPTH);
    const u32 dpt = r.blitter.pointer(Blitter::BLTDPTH);
    u32 budget = 100;
    CHECK(!r.blitter.run(budget));
    CHECK_EQ(budget, 100u);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTAPTH), apt);
    CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), dpt);
    CHECK_EQ(r.get(0x200), 0x1234u);
    CHECK_EQ(r.get(0x202), 0u);
    CHECK(!r.blitter.busy());
    CHECK(!r.blitter.zero());
}

// A big blit past the largest BLTSIZE one still ends through repeated runs
// when no write holds the blitter.
void a_big_blit_still_ends_through_repeated_runs() {
    Rig r(0x40000);
    r.set_pointer(Blitter::BLTDPTH, 0x10000);
    r.set_modulo(Blitter::BLTDMOD, 0);
    r.blitter.write_word(Blitter::BLTCON0, 0x01FF);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    r.blitter.write_word(Blitter::BLTSIZV, 40);
    CHECK(r.blitter.write_word(Blitter::BLTSIZH, 0));
    CHECK(r.blitter.busy());
    CHECK_EQ(r.get(0x10000 + 31 * 4096), 0xFFFFu);
    CHECK_EQ(r.get(0x10000 + 32 * 4096), 0u);
    u32 runs = 0;
    while (r.blitter.busy()) {
        u32 budget = 4096;
        const bool ended = r.blitter.run(budget);
        ++runs;
        CHECK_EQ(ended, !r.blitter.busy());
    }
    CHECK_EQ(runs, 4u);
    for (u32 row = 0; row < 40; ++row) {
        CHECK_EQ(r.get(0x10000 + row * 4096), 0xFFFFu);
        CHECK_EQ(r.get(0x10000 + row * 4096 + 4094), 0xFFFFu);
    }
    CHECK_EQ(r.get(0x10000 + 40 * 4096), 0u);
}

// A write holds the blitter while its hook runs and lets it go after.
void a_write_holds_the_blitter_while_its_rows_run() {
    struct Probe {
        explicit Probe(Blitter* target) : blitter(target) {}
        Blitter* blitter;
        u32 calls = 0;
        bool held = true;
    };
    Rig r;
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.set_modulo(Blitter::BLTDMOD, 4);
    Probe probe{&r.blitter};
    r.blitter.set_written_hook(
        [](void* ctx, u32, u32) {
            auto* probe = static_cast<Probe*>(ctx);
            ++probe->calls;
            // The blit is held: a second try finds it taken.
            probe->held = probe->held && !probe->blitter->try_hold();
        },
        &probe);
    r.run(kClear, 0, 2, 2);
    CHECK_EQ(probe.calls, 2u);
    CHECK(probe.held);
    CHECK(r.blitter.try_hold());
    r.blitter.release();
}

// The copper's try_hold and start leave the blit for run to run, and a
// try that finds the blit held starts nothing and changes nothing.
void a_hold_in_hand_starts_a_blit_for_run() {
    Rig r;
    r.put(0x100, 0x1234);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.try_hold());
    CHECK(!r.blitter.try_hold());
    u32 idle = 7;
    CHECK(!r.blitter.run(idle));
    CHECK_EQ(idle, 7u);
    CHECK(r.blitter.start(bltsize_of(static_cast<u16>((1 << 6) | 1))));
    r.blitter.release();
    CHECK(r.blitter.busy());
    CHECK_EQ(r.get(0x200), 0u);
    u32 budget = 1;
    CHECK(r.blitter.run(budget));
    CHECK_EQ(budget, 0u);
    CHECK_EQ(r.get(0x200), 0x1234u);
    CHECK(!r.blitter.busy());
}

// The in-place exclusive fill the stress tests apply: 3 rows of 2 words,
// which a second pass over the same rows would change.
constexpr u32 kEdges = 0x100;
constexpr u16 kEdgeWords[] = {0x8000, 0x0000, 0x0004, 0x8000, 0x0010, 0x0001};

void put_edges(Rig& r) {
    for (u32 i = 0; i < 6; ++i) {
        r.put(kEdges + i * 2, kEdgeWords[i]);
    }
    r.set_pointer(Blitter::BLTAPTH, kEdges + 10);
    r.set_pointer(Blitter::BLTDPTH, kEdges + 10);
    r.blitter.write_word(Blitter::BLTCON0, kACopy);
    r.blitter.write_word(Blitter::BLTCON1, 0x0012);
}

// Ends the process, naming the test, if the threads of a stress test have
// not finished in time: a deadlock must fail, not hang.
struct Watchdog {
    explicit Watchdog(const char* name) : name_(name), thread_([this] { watch(); }) {}
    ~Watchdog() {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            done_ = true;
        }
        wake_.notify_all();
        thread_.join();
    }

private:
    void watch() {
        std::unique_lock<std::mutex> lock(mutex_);
        if (!wake_.wait_for(lock, std::chrono::seconds(60), [this] { return done_; })) {
            std::fprintf(stderr, "%s: deadlock\n", name_);
            std::_Exit(1);
        }
    }
    const char* name_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool done_ = false;
    std::thread thread_;
};

// A processor's writes of BLTSIZE on one thread and ticks' runs on another,
// for a long time: no write waits for ever, and every blit is applied once.
void writes_and_ticks_never_deadlock_and_apply_every_blit_once() {
    Watchdog watchdog("writes and ticks");
    Rig reference;
    put_edges(reference);
    reference.blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((3 << 6) | 2));
    Rig r;
    std::atomic<bool> done{false};
    std::thread ticker([&] {
        while (!done.load(std::memory_order_acquire)) {
            u32 budget = 64;
            (void)r.blitter.run(budget);
            std::this_thread::yield();
        }
    });
    u32 wrong = 0;
    for (u32 round = 0; round < 200000; ++round) {
        put_edges(r);
        r.blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((3 << 6) | 2));
        for (u32 i = 0; i < 6; ++i) {
            wrong += r.get(kEdges + i * 2) != reference.get(kEdges + i * 2) ? 1 : 0;
        }
    }
    done.store(true, std::memory_order_release);
    ticker.join();
    CHECK_EQ(wrong, 0u);
    CHECK(!r.blitter.busy());
}

// The copper's way, a try to start and a tick's run on another thread: a
// blit starts exactly once whenever the try finds the blit free, and the
// rows come out as one pass.
void tries_and_ticks_never_deadlock_and_apply_every_blit_once() {
    Watchdog watchdog("tries and ticks");
    Rig reference;
    put_edges(reference);
    reference.blitter.write_word(Blitter::BLTSIZE, static_cast<u16>((3 << 6) | 2));
    Rig r;
    std::atomic<bool> done{false};
    std::thread ticker([&] {
        while (!done.load(std::memory_order_acquire)) {
            u32 budget = 2;
            (void)r.blitter.run(budget);
            std::this_thread::yield();
        }
    });
    u32 wrong = 0;
    u32 refused = 0;
    for (u32 round = 0; round < 100000; ++round) {
        put_edges(r);
        while (!r.blitter.try_hold()) {
            ++refused;
            std::this_thread::yield();
        }
        r.blitter.start(bltsize_of(static_cast<u16>((3 << 6) | 2)));
        r.blitter.release();
        while (r.blitter.busy()) {
            std::this_thread::yield();
        }
        for (u32 i = 0; i < 6; ++i) {
            wrong += r.get(kEdges + i * 2) != reference.get(kEdges + i * 2) ? 1 : 0;
        }
    }
    done.store(true, std::memory_order_release);
    ticker.join();
    CHECK_EQ(wrong, 0u);
    (void)refused;
}

}

int main() {
    bltsize_gives_words_and_rows();
    a_plain_blit_copies_a_to_d();
    clear_writes_zero_and_sets_bzero();
    a_or_b_shifts_carries_between_words_and_masks_a();
    the_shifted_bits_carry_into_the_next_row();
    disabled_channels_take_their_data_registers();
    modulos_step_the_pointers_to_the_next_row();
    descending_runs_from_the_bottom_right_up();
    descending_masks_the_word_it_fetches_first();
    bzero_follows_the_last_blit();
    fetches_and_writes_outside_chip_memory_reach_nothing();
    fill_between_the_edges_in_both_modes();
    fill_carries_across_a_rows_words();
    fill_starts_each_rows_carry_at_fci();
    fill_follows_a_shift_and_a_mask();
    fci_alone_is_a_plain_copy();
    lines_draw_in_every_octant();
    sign_decides_the_first_step();
    the_first_pixel_goes_to_bltdpt();
    a_lines_words_are_told_of_once_each();
    sing_draws_one_pixel_a_row();
    the_texture_runs_down_from_bsh();
    a_second_bltsize_draws_the_line_on();
    an_exclusive_or_line_drawn_twice_undoes_itself();
    bzero_follows_a_lines_words();
    a_line_of_height_zero_is_1024_pixels();
    a_one_pixel_line_draws_its_first_pixel();
    a_line_past_chip_memory_reaches_nothing();
    a_line_leaves_the_data_registers_and_masks();
    a_started_fill_runs_rows_like_a_whole_one();
    disabled_a_masks_and_shifts_its_data_register();
    disabled_b_shifts_its_data_register_as_written();
    disabled_b_keeps_the_shift_of_its_write();
    a_shifted_b_mask_is_the_same_for_every_blit();
    a_c_fetch_outside_chip_memory_reads_zero();
    the_rows_written_are_told_of();
    pointers_wrap_where_told_to();
    a_started_blit_runs_rows_within_its_budget();
    a_run_during_a_bltsize_write_leaves_the_rows_to_it();
    a_blit_in_parts_carries_its_shift_across_them();
    a_started_line_runs_two_words_a_pixel();
    a_started_single_line_keeps_its_row_across_runs();
    bltsizh_starts_a_blit_of_bltsizv_rows();
    the_big_size_registers_take_their_largest_at_0();
    bltsize_sets_the_height_for_bltsizh();
    bltcon0l_writes_the_minterm_alone();
    a_line_takes_its_length_from_bltsizv();
    a_started_big_blit_runs_rows_within_its_budget();
    every_minterm_gives_its_bit_for_each_a_b_and_c();
    a_write_runs_a_big_blit_as_far_as_the_largest_bltsize();
    a_write_ends_the_largest_bltsize_blit_and_line();
    a_write_takes_the_place_of_a_started_blit();
    a_run_during_a_writes_blit_leaves_its_rows_alone();
    a_run_during_a_writes_line_leaves_its_pixels_alone();
    a_descending_fill_and_a_plain_copy_match_the_reference();
    a_run_after_a_write_ended_changes_nothing();
    a_big_blit_still_ends_through_repeated_runs();
    a_write_holds_the_blitter_while_its_rows_run();
    a_hold_in_hand_starts_a_blit_for_run();
    writes_and_ticks_never_deadlock_and_apply_every_blit_once();
    tries_and_ticks_never_deadlock_and_apply_every_blit_once();
    return check::finish("test_blitter");
}
