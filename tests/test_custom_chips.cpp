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

u32 word(u16 value) {
    return static_cast<u32>(value);
}

void vposr_reports_id_long_frame_and_v8() {
    CustomChips chips;
    chips.reset();

    const u16 high = chips.read_word(0x004, 300 * ChipsetIdentity::kLineUs);
    CHECK((high & 0x8000) != 0);
    CHECK_EQ(static_cast<u32>((high >> 8) & 0x7F), 0x20u);
    CHECK_EQ(static_cast<u32>(high & 1), 1u);

    const u16 low = chips.read_word(0x004, 100 * ChipsetIdentity::kLineUs);
    CHECK_EQ(static_cast<u32>(low & 1), 0u);
}

void vhposr_holds_line_and_hpos() {
    CustomChips chips;
    chips.reset();
    // Line 300 is 0x2C in its low byte, and 32 us in is colour clock 0x71.
    CHECK_EQ(word(chips.read_word(0x006, 300 * ChipsetIdentity::kLineUs + 32)), 0x2C71u);
}

void deniseid_is_fc() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(0x07C, 0)), 0x00FCu);
}

void the_register_is_the_word_offset() {
    CustomChips chips;
    chips.reset();
    const u64 now = 300 * ChipsetIdentity::kLineUs + 32;
    CHECK_EQ(word(chips.read_word(0xDFF004, now)), word(chips.read_word(0x004, now)));
    CHECK_EQ(word(chips.read_word(0xDFF006, now)), word(chips.read_word(0x006, now)));
}

void dmacon_sets_clears_and_masks() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0u);

    chips.write_word(0x096, static_cast<u16>(0x8000 | 0x0037));
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0x0037u);

    // The 0x0F00 here covers DMAF bits above the writable mask.
    chips.write_word(0x096, static_cast<u16>(0x8000 | 0x0F00));
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0x0737u);

    chips.write_word(0x096, 0x0700);
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0x0037u);

    // Bits outside the mask reach nothing.
    chips.write_word(0x096, static_cast<u16>(0x8000 | 0x0800));
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0x0037u);
}

void interrupt_and_audio_registers_mirror_and_mask() {
    CustomChips chips;
    chips.reset();

    chips.write_word(0x09A, static_cast<u16>(0x8000 | 0x4001));
    CHECK_EQ(word(chips.read_word(0x01C, 0)), 0x4001u);
    chips.write_word(0x09A, 0x4001);
    CHECK_EQ(word(chips.read_word(0x01C, 0)), 0u);

    chips.write_word(0x09C, static_cast<u16>(0x8000 | 0x0010));
    CHECK_EQ(word(chips.read_word(0x01E, 0)), 0x0010u);

    chips.write_word(0x09E, static_cast<u16>(0x8000 | 0x0800));
    CHECK_EQ(word(chips.read_word(0x010, 0)), 0x0800u);
}

void unmodelled_registers_and_writes_do_nothing() {
    CustomChips chips;
    chips.reset();
    CHECK_EQ(word(chips.read_word(0x000, 0)), 0u);
    CHECK_EQ(word(chips.read_word(0x100, 0)), 0u);

    // VPOSR and the DMACON read mirror are read only.
    chips.write_word(0x004, 0xFFFF);
    CHECK_EQ(word(chips.read_word(0x004, 0)), 0xA000u);
    chips.write_word(0x002, static_cast<u16>(0x8000 | 0x07FF));
    CHECK_EQ(word(chips.read_word(0x002, 0)), 0u);
}

}  // namespace

int main() {
    vposr_reports_id_long_frame_and_v8();
    vhposr_holds_line_and_hpos();
    deniseid_is_fc();
    the_register_is_the_word_offset();
    dmacon_sets_clears_and_masks();
    interrupt_and_audio_registers_mirror_and_mask();
    unmodelled_registers_and_writes_do_nothing();
    return check::finish("test_custom_chips");
}
