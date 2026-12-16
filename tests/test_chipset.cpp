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

#include "hardware/chipset.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

void denise_is_ecs() {
    CHECK_EQ(static_cast<u32>(denise_id_of(Chipset::Ecs)), 0xFCu);
}

void chip_sets_add_up() {
    CHECK(!chipset_at_least(Chipset::Ocs, Chipset::Ecs));
    CHECK(chipset_at_least(Chipset::Ecs, Chipset::Ecs));
    CHECK(chipset_at_least(Chipset::Aga, Chipset::Ecs));
    CHECK(chipset_at_least(Chipset::Hombre, Chipset::Ecs));
    CHECK(!chipset_at_least(Chipset::Ecs, Chipset::Aga));
    CHECK(chipset_at_least(Chipset::Hombre, Chipset::Aga));
    CHECK(!chipset_at_least(Chipset::Aga, Chipset::Hombre));
    CHECK(chipset_at_least(Chipset::Ocs, Chipset::Ocs));
    CHECK_EQ(static_cast<u32>(agnus_id_of(Chipset::Hombre, VideoStandard::Pal)), 0x23u);
    CHECK_EQ(static_cast<u32>(agnus_id_of(Chipset::Hombre, VideoStandard::Ntsc)), 0x33u);
    CHECK_EQ(static_cast<u32>(denise_id_of(Chipset::Hombre)), 0xF8u);
    CHECK_EQ(static_cast<u32>(chip_rev_bits(Chipset::Hombre)), 0xFu);
    CHECK_EQ(static_cast<u32>(chip_memory_type(0xF)), 3u);
    CHECK_EQ(static_cast<u32>(chip_memory_type(0x3)), 0u);
    CHECK_EQ(static_cast<u32>(chip_memory_type(0)), 0u);
    CHECK_EQ(static_cast<u32>(chip_memory_type(0x4)), 3u);
}

void pal_lines_are_all_227_clocks() {
    const LineCount start = lines_after(kPalTiming, 0);
    CHECK_EQ(start.lines, 0u);
    CHECK_EQ(start.hpos, 0u);
    CHECK_EQ(lines_after(kPalTiming, 226).hpos, 226u);
    CHECK_EQ(lines_after(kPalTiming, 227).lines, 1u);
    CHECK_EQ(lines_after(kPalTiming, 227).hpos, 0u);
    CHECK_EQ(lines_after(kPalTiming, 454).lines, 2u);
    CHECK_EQ(lines_after(kPalTiming, 313 * 227).lines, 313u);
    CHECK_EQ(line_start(kPalTiming, 1), 227u);
    CHECK_EQ(line_start(kPalTiming, 313), 313u * 227u);
}

void ntsc_lines_take_turns_at_228_and_227_clocks() {
    CHECK_EQ(lines_after(kNtscTiming, 227).lines, 0u);
    CHECK_EQ(lines_after(kNtscTiming, 227).hpos, 227u);
    CHECK_EQ(lines_after(kNtscTiming, 228).lines, 1u);
    CHECK_EQ(lines_after(kNtscTiming, 454).hpos, 226u);
    CHECK_EQ(lines_after(kNtscTiming, 455).lines, 2u);
    CHECK_EQ(line_start(kNtscTiming, 1), 228u);
    CHECK_EQ(line_start(kNtscTiming, 2), 455u);
    // 263 lines make 59833 colour clocks.
    CHECK_EQ(line_start(kNtscTiming, 263), 59833u);
    for (u64 c = 0; c < 2000; ++c) {
        const LineCount n = lines_after(kNtscTiming, c);
        CHECK(c >= line_start(kNtscTiming, n.lines));
        CHECK_EQ(c - line_start(kNtscTiming, n.lines), static_cast<u64>(n.hpos));
    }
}

// A PAL bit as the system last wrote it follows the system's standard,
// one the program changed picks its own; once picked, the bit rules.
void beamcon_follows_the_system_until_the_program_changes_it() {
    using enum StandardStep;
    constexpr VideoStandard kPal = VideoStandard::Pal;
    constexpr VideoStandard kNtsc = VideoStandard::Ntsc;
    // The system went PAL just before the program took the copper, or
    // while it had it, and the bit still says NTSC as written.
    CHECK(program_standard_step(false, kNtsc, false, kPal) == FollowSystem);
    CHECK(program_standard_step(true, kPal, false, kPal) == Keep);
    CHECK(program_standard_step(true, kPal, false, kNtsc) == FollowSystem);
    // The program wrote the other standard's bit.
    CHECK(program_standard_step(false, kPal, false, kPal) == Pick);
    CHECK(program_standard_step(true, kNtsc, false, kNtsc) == Pick);
    // Picked: the bit stands even where it reads as the system wrote it.
    CHECK(program_standard_step(false, kPal, true, kNtsc) == Keep);
    CHECK(program_standard_step(true, kPal, true, kNtsc) == Pick);
}

// DIWSTOP's line bit 8 is the complement of its bit 7.
void window_stop_line_has_v8_opposite_v7() {
    CHECK_EQ(window_stop_line(0x2BC8), 0x12Bu);
    CHECK_EQ(window_stop_line(0xF4C1), 0xF4u);
    CHECK_EQ(window_stop_line(0x2CC1), 0x12Cu);
    CHECK_EQ(window_stop_line(0x0000), 0x100u);
    CHECK_EQ(window_stop_line(0x06C1), 0x106u);
    CHECK_EQ(window_stop_line(0x07C1), 0x107u);
    CHECK_EQ(window_stop_line(0xFFC1), 0xFFu);
}

// A window stopping below the NTSC frame picks PAL, and a window that made
// the machine PAL keeps it until the program writes the bit itself.
void a_window_below_the_ntsc_frame_picks_pal() {
    using enum WindowStep;
    constexpr VideoStandard kPal = VideoStandard::Pal;
    constexpr VideoStandard kNtsc = VideoStandard::Ntsc;
    // A window from line 0x2B to 0x12B, past the 263 lines of an NTSC frame.
    CHECK(program_window_step(0x2BC8, false, false, kNtsc) == PickPal);
    // A window ending at line 0xF4, inside the NTSC frame.
    CHECK(program_window_step(0xF4C1, false, false, kNtsc) == Bit);
    // A window stopping at line 263, the whole NTSC frame.
    CHECK(program_window_step(0x07C1, false, false, kNtsc) == Bit);
    // A window stopping one line past the NTSC frame.
    CHECK(program_window_step(0x08C1, false, false, kNtsc) == PickPal);
    // An NTSC-frame window on a PAL machine leaves the bit to decide.
    CHECK(program_window_step(0x2BC8, false, false, kPal) == Bit);
    // A window that made the machine PAL keeps it, whatever it opens next.
    CHECK(program_window_step(0xF4C1, false, true, kPal) == Keep);
    // The program wrote BEAMCON0's bit itself.
    CHECK(program_window_step(0x2BC8, true, false, kNtsc) == Bit);
    CHECK(program_window_step(0x2BC8, true, true, kPal) == Bit);
}

}  // namespace

int main() {
    denise_is_ecs();
    chip_sets_add_up();
    pal_lines_are_all_227_clocks();
    ntsc_lines_take_turns_at_228_and_227_clocks();
    beamcon_follows_the_system_until_the_program_changes_it();
    window_stop_line_has_v8_opposite_v7();
    a_window_below_the_ntsc_frame_picks_pal();
    return check::finish("test_chipset");
}
