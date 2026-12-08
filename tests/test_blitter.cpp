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

#include <utility>
#include <vector>

#include "hardware/blitter.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u16 kACopy = 0x09F0;
constexpr u16 kClear = 0x0100;
constexpr u16 kAOrB = 0x0DFC;

struct Rig {
    std::vector<u8> memory = std::vector<u8>(0x10000);
    Blitter blitter;

    Rig() {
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
};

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

// Line mode still writes nothing; FCI alone is no fill and leaves a plain
// copy.
void line_mode_writes_nothing() {
    Rig r;
    r.put(0x100, 0x1234);
    for (const u16 con1 : {0x0001, 0x0003, 0x0005, 0x0019}) {
        r.put(0x200, 0x5555);
        r.set_pointer(Blitter::BLTAPTH, 0x100);
        r.set_pointer(Blitter::BLTDPTH, 0x200);
        r.run(kACopy, con1, 1, 1);
        CHECK_EQ(r.get(0x200), 0x5555u);
        CHECK_EQ(r.blitter.pointer(Blitter::BLTDPTH), 0x200u);
    }
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.run(kACopy, 0x0004, 1, 1);
    CHECK_EQ(r.get(0x200), 0x1234u);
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
    CHECK(r.blitter.start(size));
    const BlitWrites writes = r.blitter.writes(size);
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
    CHECK_EQ(r.blitter.writes(0x0041).first, 0x200u);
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
    CHECK(r.blitter.start(static_cast<u16>((8 << 6) | 4)));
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

// The shifters carry across the parts of a blit as across its rows.
void a_blit_in_parts_carries_its_shift_across_them() {
    Rig r;
    r.put(0x100, 0x0001);
    r.put(0x102, 0x0000);
    r.set_pointer(Blitter::BLTAPTH, 0x100);
    r.set_pointer(Blitter::BLTDPTH, 0x200);
    r.blitter.write_word(Blitter::BLTCON0, static_cast<u16>(kACopy | 0x1000));
    r.blitter.write_word(Blitter::BLTCON1, 0);
    CHECK(r.blitter.start(static_cast<u16>((2 << 6) | 1)));
    u32 one = 1;
    CHECK(!r.blitter.run(one));
    u32 another = 1;
    CHECK(r.blitter.run(another));
    CHECK_EQ(r.get(0x200), 0u);
    CHECK_EQ(r.get(0x202), 0x8000u);
}

}

int main() {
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
    line_mode_writes_nothing();
    a_started_fill_runs_rows_like_a_whole_one();
    disabled_a_masks_and_shifts_its_data_register();
    disabled_b_shifts_its_data_register_as_written();
    disabled_b_keeps_the_shift_of_its_write();
    a_shifted_b_mask_is_the_same_for_every_blit();
    a_c_fetch_outside_chip_memory_reads_zero();
    the_rows_written_are_told_of();
    pointers_wrap_where_told_to();
    a_started_blit_runs_rows_within_its_budget();
    a_blit_in_parts_carries_its_shift_across_them();
    return check::finish("test_blitter");
}
