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

#include "hardware/custom_chips.hpp"
#include "hardware/chipset.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u32 kUnusedRegister = 0x100;

u32 word(u16 value) {
    return static_cast<u32>(value);
}

void vposr_reports_id_long_frame_and_v8() {
    CustomChips chips;
    chips.reset();

    const u16 high = chips.read_word(CustomChips::VPOSR, 300 * ChipsetIdentity::kLineUs);
    CHECK((high & CustomChips::kLongFrame) != 0);
    CHECK_EQ(static_cast<u32>((high >> 8) & 0x7F), 0x20u);
    CHECK_EQ(static_cast<u32>(high & 1), 1u);

    const u16 low = chips.read_word(CustomChips::VPOSR, 100 * ChipsetIdentity::kLineUs);
    CHECK_EQ(static_cast<u32>(low & 1), 0u);
}

void vhposr_holds_line_and_hpos() {
    CustomChips chips;
    chips.reset();
    // Line 300 is 0x2C in its low byte, and 32 us in is colour clock 0x71.
    CHECK_EQ(word(chips.read_word(CustomChips::VHPOSR, 300 * ChipsetIdentity::kLineUs + 32)),
             0x2C71u);
}

void deniseid_is_fc() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, 0)), 0x00FCu);
}

void pulled_up_inputs_read_high() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::POTGOR, 0)), 0xFF00u);
    CHECK_EQ(word(chips.read_word(CustomChips::SERDATR, 0)), 0x3800u);
}

void dmacon_sets_clears_and_masks() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0u);

    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0037));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0x0037u);

    // The 0x0F00 here covers DMAF bits above the writable mask.
    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0F00));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0x0737u);

    chips.write_word(CustomChips::DMACON, 0x0700);
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0x0037u);

    // Bits outside the mask reach nothing.
    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0800));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0x0037u);
}

void interrupt_and_audio_registers_mirror_and_mask() {
    CustomChips chips;
    chips.reset();

    chips.write_word(CustomChips::INTENA, static_cast<u16>(CustomChips::kSetClear | 0x4001));
    CHECK_EQ(word(chips.read_word(CustomChips::INTENAR, 0)), 0x4001u);
    chips.write_word(CustomChips::INTENA, 0x4001);
    CHECK_EQ(word(chips.read_word(CustomChips::INTENAR, 0)), 0u);

    chips.write_word(CustomChips::INTREQ, static_cast<u16>(CustomChips::kSetClear | 0x0010));
    CHECK_EQ(word(chips.read_word(CustomChips::INTREQR, 0)), 0x0010u);

    chips.write_word(CustomChips::ADKCON, static_cast<u16>(CustomChips::kSetClear | 0x0800));
    CHECK_EQ(word(chips.read_word(CustomChips::ADKCONR, 0)), 0x0800u);
}

void unmodelled_registers_and_writes_do_nothing() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(kUnusedRegister, 0)), 0u);

    // VPOSR and the DMACON read mirror are read only.
    chips.write_word(CustomChips::VPOSR, 0xFFFF);
    CHECK_EQ(word(chips.read_word(CustomChips::VPOSR, 0)), 0xA000u);
    chips.write_word(CustomChips::DMACONR, static_cast<u16>(CustomChips::kSetClear | 0x07FF));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, 0)), 0u);
}

}  // namespace

int main() {
    vposr_reports_id_long_frame_and_v8();
    vhposr_holds_line_and_hpos();
    deniseid_is_fc();
    pulled_up_inputs_read_high();
    dmacon_sets_clears_and_masks();
    interrupt_and_audio_registers_mirror_and_mask();
    unmodelled_registers_and_writes_do_nothing();
    return check::finish("test_custom_chips");
}
