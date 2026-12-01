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

void identity_is_pal_ecs() {
    CHECK_EQ(ChipsetIdentity::kLinesPerFrame, 312u);
    CHECK_EQ(ChipsetIdentity::kColourClocksPerLine, 227u);
    CHECK_EQ(ChipsetIdentity::kLineUs, 64u);
    CHECK_EQ(ChipsetIdentity::kFrameUs, 19968u);
    CHECK_EQ(static_cast<u32>(ChipsetIdentity::kAgnusId), 0x20u);
    CHECK_EQ(static_cast<u32>(ChipsetIdentity::kDeniseId), 0xFCu);
}

void start_of_frame_and_line() {
    const BeamPosition at_zero = beam_at(0);
    CHECK_EQ(at_zero.line, 0u);
    CHECK_EQ(at_zero.hpos, 0u);

    // The last microsecond of a line is 63 * 227 / 64 colour clocks in.
    const BeamPosition end_of_first_line = beam_at(63);
    CHECK_EQ(end_of_first_line.line, 0u);
    CHECK_EQ(end_of_first_line.hpos, 223u);

    const BeamPosition second_line = beam_at(64);
    CHECK_EQ(second_line.line, 1u);
    CHECK_EQ(second_line.hpos, 0u);
}

void hpos_follows_the_colour_clock() {
    // 32 us into line 300 is 32 * 227 / 64 = 113 colour clocks.
    const BeamPosition p = beam_at(300 * 64 + 32);
    CHECK_EQ(p.line, 300u);
    CHECK_EQ(p.hpos, 113u);
}

void last_line_and_frame_wrap() {
    const BeamPosition last = beam_at(ChipsetIdentity::kFrameUs - 1);
    CHECK_EQ(last.line, 311u);
    CHECK_EQ(last.hpos, 223u);

    const BeamPosition wrapped = beam_at(ChipsetIdentity::kFrameUs);
    CHECK_EQ(wrapped.line, 0u);
    CHECK_EQ(wrapped.hpos, 0u);

    const BeamPosition after_wrap = beam_at(2 * ChipsetIdentity::kFrameUs + 32);
    CHECK_EQ(after_wrap.line, 0u);
    CHECK_EQ(after_wrap.hpos, 113u);
}

void lines_above_256_are_reported() {
    const BeamPosition p = beam_at(256 * 64);
    CHECK_EQ(p.line, 256u);
    CHECK_EQ(p.hpos, 0u);
}

void hpos_stays_within_the_line() {
    for (u32 us = 0; us < ChipsetIdentity::kLineUs; ++us) {
        CHECK(beam_at(us).hpos < ChipsetIdentity::kColourClocksPerLine);
    }
}

}  // namespace

int main() {
    identity_is_pal_ecs();
    start_of_frame_and_line();
    hpos_follows_the_colour_clock();
    last_line_and_frame_wrap();
    lines_above_256_are_reported();
    hpos_stays_within_the_line();
    return check::finish("test_chipset");
}
