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

#include "hardware/custom_chips.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

constexpr u32 kUnusedRegister = 0x100;

u32 word(u16 value) {
    return static_cast<u32>(value);
}

VideoNow at(u32 line, u32 hpos, VideoStandard standard = VideoStandard::Pal) {
    VideoNow v{};
    v.standard = standard;
    v.line = line;
    v.hpos = hpos;
    return v;
}

const VideoNow kStart = at(0, 0);

void vposr_reports_id_long_frame_and_v8() {
    CustomChips chips{};
    chips.reset();

    const u16 high = chips.read_word(CustomChips::VPOSR, at(300, 0));
    CHECK((high & CustomChips::kLongFrame) != 0);
    CHECK_EQ(static_cast<u32>((high >> 8) & 0x7F), 0x20u);
    CHECK_EQ(static_cast<u32>(high & 1), 1u);

    const u16 low = chips.read_word(CustomChips::VPOSR, at(100, 0));
    CHECK_EQ(static_cast<u32>(low & 1), 0u);

    // An NTSC Agnus has bit 12 set in its identity.
    const u16 ntsc = chips.read_word(CustomChips::VPOSR, at(10, 0, VideoStandard::Ntsc));
    CHECK_EQ(static_cast<u32>((ntsc >> 8) & 0x7F), 0x30u);
    CHECK((ntsc & CustomChips::kLongFrame) != 0);
}

void vhposr_holds_line_and_hpos() {
    CustomChips chips{};
    chips.reset();
    // Line 300 is 0x2C in its low byte.
    CHECK_EQ(word(chips.read_word(CustomChips::VHPOSR, at(300, 0x71))), 0x2C71u);
}

void deniseid_is_fc() {
    CustomChips chips{};
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, kStart)), 0x00FCu);
}

// VPOSR's Agnus or Alice and DENISEID's Denise or Lisa are the chip set's,
// and a reset keeps the chip set.
void the_chip_set_names_its_chips() {
    CustomChips chips{};
    chips.reset();
    CHECK(chips.chipset() == Chipset::Ecs);
    const auto vposr = [&](VideoStandard standard) {
        return word(chips.read_word(CustomChips::VPOSR, at(300, 0, standard)));
    };
    CHECK_EQ(vposr(VideoStandard::Pal), 0xA001u);
    CHECK_EQ(vposr(VideoStandard::Ntsc) & 0x7F00u, 0x3000u);
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, kStart)), 0x00FCu);

    chips.set_chipset(Chipset::Ocs);
    CHECK_EQ(vposr(VideoStandard::Pal), 0x8001u);
    CHECK_EQ(vposr(VideoStandard::Ntsc) & 0x7F00u, 0x1000u);
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, kStart)), 0xFFFFu);

    chips.set_chipset(Chipset::Aga);
    CHECK_EQ(vposr(VideoStandard::Pal), 0xA301u);
    CHECK_EQ(vposr(VideoStandard::Ntsc) & 0x7F00u, 0x3300u);
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, kStart)), 0x00F8u);

    chips.set_chipset(Chipset::Hombre);
    CHECK_EQ(vposr(VideoStandard::Pal), 0xA301u);
    CHECK_EQ(vposr(VideoStandard::Ntsc) & 0x7F00u, 0x3300u);
    CHECK_EQ(word(chips.read_word(CustomChips::DENISEID, kStart)), 0x00F8u);

    chips.reset();
    CHECK(chips.chipset() == Chipset::Hombre);
}

// An original Agnus and Denise have no BEAMCON0 and none of BPLCON0's later
// bits; the ECS and AGA chips keep both.
void ocs_has_no_ecs_registers() {
    CustomChips chips{};
    chips.reset();
    chips.set_chipset(Chipset::Ocs);
    CHECK(!chips.has_beamcon0());
    chips.write_word(CustomChips::BEAMCON0, CustomChips::kBeamconPal);
    CHECK_EQ(word(chips.beamcon0()), 0u);
    chips.write_word(CustomChips::BPLCON0, 0xFFFF);
    CHECK_EQ(word(chips.bplcon0()), 0xFF0Eu);
    for (const Chipset later : {Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        chips.set_chipset(later);
        CHECK(chips.has_beamcon0());
        chips.write_word(CustomChips::BEAMCON0, CustomChips::kBeamconPal);
        CHECK_EQ(word(chips.beamcon0()), word(CustomChips::kBeamconPal));
        chips.write_word(CustomChips::BEAMCON0, 0);
        chips.write_word(CustomChips::BPLCON0, 0xFFFF);
        CHECK_EQ(word(chips.bplcon0()), 0xFFFFu);
    }
}

void pulled_up_inputs_read_high() {
    CustomChips chips{};
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::POTGOR, kStart)), 0xFF00u);
    CHECK_EQ(word(chips.read_word(CustomChips::SERDATR, kStart)), 0x3800u);
}

void dmacon_sets_clears_and_masks() {
    CustomChips chips{};
    chips.reset();
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0u);

    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0037));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0x0037u);

    // The 0x0F00 here covers DMAF bits above the writable mask.
    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0F00));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0x0737u);

    chips.write_word(CustomChips::DMACON, 0x0700);
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0x0037u);

    // Bits outside the mask reach nothing.
    chips.write_word(CustomChips::DMACON, static_cast<u16>(CustomChips::kSetClear | 0x0800));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0x0037u);
}

void interrupt_and_audio_registers_mirror_and_mask() {
    CustomChips chips{};
    chips.reset();

    chips.write_word(CustomChips::INTENA, static_cast<u16>(CustomChips::kSetClear | 0x4001));
    CHECK_EQ(word(chips.read_word(CustomChips::INTENAR, kStart)), 0x4001u);
    chips.write_word(CustomChips::INTENA, 0x4001);
    CHECK_EQ(word(chips.read_word(CustomChips::INTENAR, kStart)), 0u);

    chips.write_word(CustomChips::INTREQ, static_cast<u16>(CustomChips::kSetClear | 0x0010));
    CHECK_EQ(word(chips.read_word(CustomChips::INTREQR, kStart)), 0x0010u);

    chips.write_word(CustomChips::ADKCON, static_cast<u16>(CustomChips::kSetClear | 0x0800));
    CHECK_EQ(word(chips.read_word(CustomChips::ADKCONR, kStart)), 0x0800u);
}

void sprite_registers_keep_their_words_and_arm() {
    CustomChips chips{};
    chips.reset();

    // SPR3PTH and SPR3PTL join into one pointer whose bit 0 is always 0.
    chips.write_word(CustomChips::SPR0PTH + 12, 0x0001);
    chips.write_word(CustomChips::SPR0PTH + 14, 0x2345);
    CHECK_EQ(chips.sprpt(3), 0x12344u);

    chips.write_word(CustomChips::SPR0POS + 40, 0x2C40);
    chips.write_word(CustomChips::SPR0CTL + 40, 0x3007);
    chips.write_word(CustomChips::SPR0DATB + 40, 0x1234);
    CHECK_EQ(word(chips.sprpos(5)), 0x2C40u);
    CHECK_EQ(word(chips.sprctl(5)), 0x3007u);
    CHECK_EQ(word(chips.sprdatb(5)), 0x1234u);
    CHECK(!chips.sprite_armed(5));

    chips.write_word(CustomChips::SPR0DATA + 40, 0x8001);
    CHECK(chips.sprite_armed(5));
    CHECK_EQ(word(chips.sprdata(5)), 0x8001u);
    CHECK(!chips.sprite_armed(4));

    chips.write_word(CustomChips::SPR0CTL + 40, 0x3007);
    CHECK(!chips.sprite_armed(5));

    CHECK_EQ(word(chips.read_word(CustomChips::SPR0PTH + 12, kStart)), 0u);
    CHECK_EQ(word(chips.read_word(CustomChips::SPR0POS + 40, kStart)), 0u);
    CHECK_EQ(word(chips.read_word(CustomChips::SPR0DATA + 40, kStart)), 0u);
}

void unmodelled_registers_and_writes_do_nothing() {
    CustomChips chips{};
    chips.reset();
    CHECK_EQ(word(chips.read_word(kUnusedRegister, kStart)), 0u);

    // VPOSR and the DMACON read mirror are read only.
    chips.write_word(CustomChips::VPOSR, 0xFFFF);
    CHECK_EQ(word(chips.read_word(CustomChips::VPOSR, kStart)), 0xA000u);
    chips.write_word(CustomChips::DMACONR, static_cast<u16>(CustomChips::kSetClear | 0x07FF));
    CHECK_EQ(word(chips.read_word(CustomChips::DMACONR, kStart)), 0u);
}

}  // namespace

int main() {
    vposr_reports_id_long_frame_and_v8();
    vhposr_holds_line_and_hpos();
    deniseid_is_fc();
    the_chip_set_names_its_chips();
    ocs_has_no_ecs_registers();
    pulled_up_inputs_read_high();
    dmacon_sets_clears_and_masks();
    interrupt_and_audio_registers_mirror_and_mask();
    sprite_registers_keep_their_words_and_arm();
    unmodelled_registers_and_writes_do_nothing();
    return check::finish("test_custom_chips");
}
