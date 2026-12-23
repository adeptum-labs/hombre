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

#include "check.hpp"
#include "hardware/moving_registers.hpp"

using namespace hombre;

namespace {

constexpr u32 kCiaA = 0xBFE001;
constexpr u32 kCiaB = 0xBFD000;

constexpr u32 custom(u32 reg) {
    return kCustomStart + reg;
}

void the_beam_and_the_collisions_move_on_by_themselves() {
    const u32 moving[] = {CustomChips::VPOSR, CustomChips::VHPOSR, CustomChips::CLXDAT};
    for (u32 reg : moving) {
        CHECK(reads_a_counter(custom(reg), 1));
        CHECK(reads_a_counter(custom(reg) + 1, 1));
        CHECK(reads_a_counter(custom(reg), 2));
        CHECK(reads_a_counter(custom(reg), 4));
    }
}

void ports_and_latched_flags_wait_for_the_program() {
    // DMACONR, the joystick and mouse counters, which count input rather than
    // time, ADKCONR, the paddle counters and the serial and disk byte ports,
    // which read the same here however late, the pins of POTGOR, the
    // interrupt enables and requests, and DENISEID.
    const u32 kept[] = {CustomChips::DMACONR, CustomChips::JOY0DAT, CustomChips::JOY1DAT,
                        CustomChips::ADKCONR, 0x012, 0x014, CustomChips::POTGOR,
                        CustomChips::SERDATR, CustomChips::DSKBYTR, CustomChips::INTENAR,
                        CustomChips::INTREQR, 0x07C};
    for (u32 reg : kept) {
        CHECK(!reads_a_counter(custom(reg), 1));
        CHECK(!reads_a_counter(custom(reg) + 1, 1));
        CHECK(!reads_a_counter(custom(reg), 2));
    }
}

void any_byte_of_a_read_counts() {
    // A long at DMACONR reaches VPOSR and one at JOY1DAT reaches CLXDAT; one
    // at DSKDATR reaches no further than JOY0DAT.
    CHECK(reads_a_counter(custom(CustomChips::DMACONR), 4));
    CHECK(reads_a_counter(custom(CustomChips::VHPOSR), 4));
    CHECK(!reads_a_counter(custom(0x008), 4));
    CHECK(reads_a_counter(custom(0x00C), 4));
    CHECK(!reads_a_counter(custom(CustomChips::ADKCONR), 4));
    // A read that starts below the custom chips and ends in them.
    CHECK(!reads_a_counter(kCustomStart - 2, 4));
}

void the_custom_registers_repeat_up_to_their_end() {
    CHECK(reads_a_counter(custom(0x200 + CustomChips::VPOSR), 2));
    CHECK(reads_a_counter(custom(0xE00 + CustomChips::VHPOSR), 2));
    CHECK(!reads_a_counter(custom(0x200 + CustomChips::INTREQR), 2));
    // The long at the last register wraps onto the first.
    CHECK(!reads_a_counter(custom(0x1FE), 4));
    CHECK(reads_a_counter(custom(0x202), 4));
    // Past the custom chips there is no beam: ROM and plain addresses.
    CHECK(!reads_a_counter(kCustomEnd + CustomChips::VPOSR, 2));
    CHECK(!reads_a_counter(0xC00000 + CustomChips::VPOSR, 2));
}

void the_cia_timers_and_time_of_day_move_on_by_themselves() {
    for (u32 reg = 0; reg <= Cia::kRegisterMask; ++reg) {
        const bool counts = reg >= Cia::TALO && reg <= Cia::TODHI;
        CHECK_EQ(reads_a_counter(kCiaA + reg * 0x100, 1), counts);
        CHECK_EQ(reads_a_counter(kCiaB + reg * 0x100, 1), counts);
        // A word carries CIA-B high and CIA-A low.
        CHECK_EQ(reads_a_counter(kCiaA - 1 + reg * 0x100, 2), counts);
        CHECK_EQ(reads_a_counter(kCiaB + reg * 0x100, 2), counts);
    }
    // PRA, the serial register, ICR and the control registers keep what
    // happened until they are read.
    CHECK(!reads_a_counter(kCiaA, 1));
    CHECK(!reads_a_counter(0xBFEC01, 1));
    CHECK(!reads_a_counter(0xBFED01, 1));
    CHECK(!reads_a_counter(0xBFDD00, 1));
    CHECK(!reads_a_counter(0xBFEE01, 1));
}

void a_cia_counts_only_where_a_chip_answers() {
    // Mirrors: the register is in bits 8 to 11 wherever the chip is selected.
    CHECK(reads_a_counter(0xA00401, 1));
    CHECK(reads_a_counter(0xBF4400, 1));
    // CIA-A wants an odd byte with bit 12 clear, CIA-B an even one with bit
    // 13 clear; a byte that selects neither reads zero.
    CHECK(!reads_a_counter(0xBFF401, 1));
    CHECK(!reads_a_counter(0xBFE400, 1));
    // Both at once, with bits 12 and 13 clear.
    CHECK(reads_a_counter(0xBFC400, 1));
    CHECK(reads_a_counter(0xBFC401, 1));
    // A long reaches the registers of both its words.
    CHECK(!reads_a_counter(0xBFE201, 4));
    CHECK(reads_a_counter(0xBFE3FF, 4));
}

}

int main() {
    the_beam_and_the_collisions_move_on_by_themselves();
    ports_and_latched_flags_wait_for_the_program();
    any_byte_of_a_read_counts();
    the_custom_registers_repeat_up_to_their_end();
    the_cia_timers_and_time_of_day_move_on_by_themselves();
    a_cia_counts_only_where_a_chip_answers();
    return check::finish("test_moving_registers");
}
