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
#include <vector>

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

// A PAL Agnus comes out of reset with BEAMCON0's PAL bit set, an NTSC one
// with it clear; an original Agnus has no BEAMCON0 and reads none.
void beamcon0_resets_to_the_machines_standard() {
    CustomChips chips{};
    chips.reset();
    CHECK_EQ(word(chips.beamcon0()), word(CustomChips::kBeamconPal));
    chips.reset(VideoStandard::Ntsc);
    CHECK_EQ(word(chips.beamcon0()), 0u);
    chips.reset(VideoStandard::Pal);
    chips.set_chipset(Chipset::Ocs);
    CHECK_EQ(word(chips.beamcon0()), 0u);
    chips.set_chipset(Chipset::Aga);
    CHECK_EQ(word(chips.beamcon0()), word(CustomChips::kBeamconPal));
}

void colour_levels_convert() {
    CHECK_EQ(rgb12(0x0F93), 0xFF9933u);
    CHECK_EQ(rgb12(0xFFFF), 0xFFFFFFu);
    CHECK_EQ(rgb12_low(0x0F93), 0x0F0903u);
    CHECK_EQ(static_cast<u32>(rgb12_of(0xFE00A5)), 0x0F0Au);
    CHECK_EQ(halved_denise(0xFF9933), 0x774411u);
    CHECK_EQ(halved_lisa(0xFF9933), 0x7F4C19u);
}

void aga_registers_start_as_old_programs_need() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        CHECK_EQ(chips.bplcon3(), CustomChips::kBplcon3Reset);
        CHECK_EQ(chips.bplcon4(), CustomChips::kBplcon4Reset);
        CHECK_EQ(chips.fmode(), 0);
        chips.write_word(CustomChips::BPLCON3, 0xFFFF);
        chips.write_word(CustomChips::BPLCON4, 0xFFFF);
        chips.write_word(CustomChips::FMODE, 0xFFFF);
        CHECK_EQ(chips.bplcon3(), 0xFEF7);
        CHECK_EQ(chips.bplcon4(), 0xFFFF);
        CHECK_EQ(chips.fmode(), 0xC00F);
        CHECK_EQ(word(chips.read_word(CustomChips::BPLCON3, kStart)), 0u);
        CHECK_EQ(word(chips.read_word(CustomChips::BPLCON4, kStart)), 0u);
        CHECK_EQ(word(chips.read_word(CustomChips::FMODE, kStart)), 0u);
    }
}

void ocs_and_ecs_have_no_aga_registers() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPLCON3, 0xE200);
        chips.write_word(CustomChips::BPLCON4, 0xFF00);
        chips.write_word(CustomChips::FMODE, 3);
        CHECK_EQ(chips.bplcon3(), CustomChips::kBplcon3Reset);
        CHECK_EQ(chips.bplcon4(), CustomChips::kBplcon4Reset);
        CHECK_EQ(chips.fmode(), 0);
    }
}

void colour_writes_set_both_nibbles() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::COLOR00 + 2, 0x0F93);
        CHECK_EQ(chips.colour_rgb(1), 0xFF9933u);
        CHECK_EQ(chips.colour(1), 0x0F93);
        chips.write_word(CustomChips::COLOR00 + 2, 0xFFFF);
        CHECK_EQ(chips.colour_rgb(1), 0xFFFFFFu);
        CHECK_EQ(chips.colour(1), 0x0FFF);
    }
}

void aga_colour_writes_go_by_bank_and_loct() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPLCON3, 0x2C00);
        chips.write_word(CustomChips::COLOR00, 0x0123);
        CHECK_EQ(chips.colour_rgb(32), 0x112233u);
        CHECK_EQ(chips.colour_rgb(0), 0u);
        chips.write_word(CustomChips::BPLCON3, 0xEC00);
        chips.write_word(CustomChips::COLOR00 + 62, 0x0ABC);
        CHECK_EQ(chips.colour_rgb(255), 0xAABBCCu);
        chips.write_word(CustomChips::BPLCON3, 0x2E00);
        chips.write_word(CustomChips::COLOR00, 0x0456);
        CHECK_EQ(chips.colour_rgb(32), 0x142536u);
        CHECK_EQ(chips.colour(32), 0x0123);
        chips.write_word(CustomChips::BPLCON3, 0x2C00);
        chips.write_word(CustomChips::COLOR00, 0x0789);
        CHECK_EQ(chips.colour_rgb(32), 0x778899u);
        chips.write_word(CustomChips::BPLCON3, 0x0C00);
        chips.write_word(CustomChips::COLOR00 + 10, 0x0F0A);
        chips.write_word(CustomChips::BPLCON3, 0x0E00);
        chips.write_word(CustomChips::COLOR00 + 10, 0x0E05);
        CHECK_EQ(chips.colour_rgb(5), 0xFE00A5u);
    }
}

// With RDRAM in BPLCON2 set Lisa gives the colour a COLORxx register names,
// the 4 bits of each level LOCT picks. Without it, and before AGA, the
// registers are write-only.
void aga_colours_read_back() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPLCON3, 0xE000);
        chips.write_word(CustomChips::COLOR00 + 6, 0x0123);
        chips.write_word(CustomChips::BPLCON3, 0xE200);
        chips.write_word(CustomChips::COLOR00 + 6, 0x0456);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 6, {}), 0u);
        chips.write_word(CustomChips::BPLCON2, 0x0100);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 6, {}), 0x0456u);
        chips.write_word(CustomChips::BPLCON3, 0xE000);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 6, {}), 0x0123u);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 4, {}), 0u);
        chips.write_word(CustomChips::BPLCON3, 0x0000);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 6, {}), 0u);
        chips.write_word(CustomChips::COLOR00 + 62, 0x0FED);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 62, {}), 0x0FEDu);
        chips.write_word(CustomChips::BPLCON2, 0x0000);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00 + 62, {}), 0u);
    }
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::COLOR00, 0x0FFF);
        chips.write_word(CustomChips::BPLCON2, 0x0100);
        CHECK_EQ(chips.read_word(CustomChips::COLOR00, {}), 0u);
    }
}

void ecs_ignores_the_bank() {
    CustomChips chips{};
    chips.set_chipset(Chipset::Ecs);
    chips.reset();
    chips.write_word(CustomChips::BPLCON3, 0x2E00);
    chips.write_word(CustomChips::COLOR00, 0x0456);
    CHECK_EQ(chips.colour_rgb(0), 0x445566u);
    CHECK_EQ(chips.colour_rgb(32), 0u);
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

void wide_sprite_data_takes_a_written_word() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::SPR0DATA + 8, 0x1234);
        CHECK_EQ(chips.sprite_data_a(1), 0x1234000012340000ull);
        CHECK_EQ(word(chips.sprdata(1)), 0x1234u);
        CHECK(chips.sprite_armed(1));
        chips.write_word(CustomChips::FMODE, 0x0004);
        chips.write_word(CustomChips::SPR0DATB + 8, 0x00FF);
        CHECK_EQ(chips.sprite_data_b(1), 0x00FF00FF00FF00FFull);
        chips.write_word(CustomChips::FMODE, 0x0008);
        chips.write_word(CustomChips::SPR0DATA + 8, 0xA5A5);
        CHECK_EQ(chips.sprite_data_a(1), 0xA5A5A5A5A5A5A5A5ull);
        chips.write_word(CustomChips::FMODE, 0x000C);
        chips.write_word(CustomChips::SPR0DATB + 8, 0x0001);
        CHECK_EQ(chips.sprite_data_b(1), 0x0001000100010001ull);
    }
    CustomChips chips{};
    chips.set_chipset(Chipset::Ecs);
    chips.reset();
    chips.write_word(CustomChips::FMODE, 0x000C);
    chips.write_word(CustomChips::SPR0DATA, 0x1234);
    CHECK_EQ(chips.sprite_data_a(0), 0x1234000012340000ull);
}

void sprite_words_follow_spagem_and_spr32() {
    CHECK_EQ(CustomChips::sprite_words_of(0), 1u);
    CHECK_EQ(CustomChips::sprite_words_of(0x0004), 2u);
    CHECK_EQ(CustomChips::sprite_words_of(0x0008), 2u);
    CHECK_EQ(CustomChips::sprite_words_of(0x000C), 4u);
    CHECK_EQ(CustomChips::sprite_words_of(0xC00F), 4u);
}

// Under AGA the eight plane pointers take their own registers; OCS and ECS
// keep the first six.
void aga_has_eight_plane_pointers() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPL7PTH, 0x0001);
        chips.write_word(CustomChips::BPL7PTL, 0x2345);
        CHECK_EQ(chips.bplpt(6), 0x00012344u);
        chips.write_word(CustomChips::BPL8PTH, 0x0002);
        chips.write_word(CustomChips::BPL8PTL, 0x6789);
        CHECK_EQ(chips.bplpt(7), 0x00026788u);
    }
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPL7PTH, 0x0001);
        chips.write_word(CustomChips::BPL7PTL, 0x2345);
        chips.write_word(CustomChips::BPL8PTH, 0x0002);
        chips.write_word(CustomChips::BPL8PTL, 0x6789);
        CHECK_EQ(chips.bplpt(6), 0u);
        CHECK_EQ(chips.bplpt(7), 0u);
    }
    CHECK(CustomChips::moves_with_the_beam(CustomChips::BPL8PTL, 2));
    CHECK(!CustomChips::moves_with_the_beam(CustomChips::BPLCON0, 2));
}

// Under AGA BPLCON1 keeps all eight scroll bits of each playfield and
// BPLCON2 keeps KILLEHB; other chip sets keep the bits they had.
void aga_keeps_every_scroll_bit_and_killehb() {
    for (const Chipset chipset : {Chipset::Aga, Chipset::Hombre}) {
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPLCON1, 0xFFFF);
        chips.write_word(CustomChips::BPLCON2, 0xFFFF);
        CHECK_EQ(word(chips.bplcon1()), 0xFFFFu);
        CHECK_EQ(word(chips.bplcon2()), 0x7FFFu);
    }
    CustomChips chips{};
    chips.set_chipset(Chipset::Ecs);
    chips.reset();
    chips.write_word(CustomChips::BPLCON1, 0xFFFF);
    chips.write_word(CustomChips::BPLCON2, 0xFFFF);
    CHECK_EQ(word(chips.bplcon1()), 0x00FFu);
    CHECK_EQ(word(chips.bplcon2()), 0x7CFFu);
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

// BLTCON0L, BLTSIZV and BLTSIZH are an ECS Agnus's: an original one
// ignores all three, and BLTSIZH starts no blit there.
void big_blits_need_an_ecs_agnus() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        const bool ecs = chipset != Chipset::Ocs;
        std::vector<u8> memory(0x4000, 0x55);
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.set_chip_memory(memory.data(), static_cast<u32>(memory.size()));
        CHECK(chips.starts_blit(CustomChips::BLTSIZE));
        CHECK_EQ(chips.starts_blit(CustomChips::BLTSIZH), ecs);
        CHECK(!chips.starts_blit(CustomChips::BLTSIZV));
        // D alone with minterm $FF; BLTCON0L then makes it $00.
        chips.write_word(CustomChips::BLTCON0, 0x01FF);
        chips.write_word(CustomChips::BLTCON1, 0);
        chips.write_word(CustomChips::BLTDMOD, 0);
        chips.write_word(CustomChips::BLTDPTH, 0);
        chips.write_word(CustomChips::BLTDPTL, 0x1000);
        chips.write_word(CustomChips::BLTCON0L, 0x0000);
        chips.write_word(CustomChips::BLTSIZV, 3);
        chips.write_word(CustomChips::BLTSIZH, 2);
        CHECK_EQ(u32{memory[0x1000]}, ecs ? 0u : 0x55u);
        CHECK_EQ(u32{memory[0x100B]}, ecs ? 0u : 0x55u);
        CHECK_EQ(u32{memory[0x100C]}, 0x55u);
        // BLTCON0L's minterm, or BLTCON0's own, decides a BLTSIZE blit.
        chips.write_word(CustomChips::BLTDPTL, 0x2000);
        chips.write_word(CustomChips::BLTSIZE, (1 << 6) | 1);
        CHECK_EQ(u32{memory[0x2000]}, ecs ? 0u : 0xFFu);
    }
}

// DIWHIGH is an ECS Agnus and Denise's: an original pair ignores it, ECS
// keeps H8 and V10 to V8, AGA H1 and H0 too. A later DIWSTRT or DIWSTOP
// puts the window back on the old scheme.
void diwhigh_gives_the_window_its_high_bits() {
    const WindowEdges old{0x2C, 0x12C, 0x81, 0x1C1, 0, 0};
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        const bool ecs = chipset != Chipset::Ocs;
        const bool aga = chipset == Chipset::Aga || chipset == Chipset::Hombre;
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::DIWSTRT, 0x2C81);
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        CHECK((chips.window_edges() == old));
        chips.write_word(CustomChips::DIWHIGH, 0xFFFF);
        CHECK_EQ(word(chips.diwhigh()), aga ? 0x3F3Fu : ecs ? 0x2727u : 0u);
        CHECK_EQ(word(chips.read_word(CustomChips::DIWHIGH, kStart)), 0u);
        const WindowEdges high{0x72C, 0x72C, 0x181, 0x1C1, aga ? 3u : 0u, aga ? 3u : 0u};
        CHECK((chips.window_edges() == (ecs ? high : old)));
        chips.write_word(CustomChips::DIWSTOP, 0x2CC1);
        CHECK((chips.window_edges() == old));
        CHECK_EQ(word(chips.diwhigh()), 0u);
        // DIWHIGH of 0 holds too: the window stops at line 0x2C and
        // position 0xC1.
        chips.write_word(CustomChips::DIWHIGH, 0);
        const WindowEdges low{0x2C, 0x2C, 0x81, 0xC1, 0, 0};
        CHECK((chips.window_edges() == (ecs ? low : old)));
        chips.reset();
        CHECK_EQ(word(chips.diwhigh()), 0u);
    }
}

// An ECS Denise keeps BPLCON3's genlock and border bits alone, and blanks
// the border only with ECSENA; an original Denise has neither.
void ecs_bplcon3_holds_the_border_bits() {
    for (const Chipset chipset : {Chipset::Ocs, Chipset::Ecs, Chipset::Aga, Chipset::Hombre}) {
        const bool ecs = chipset != Chipset::Ocs;
        const bool aga = chipset == Chipset::Aga || chipset == Chipset::Hombre;
        CustomChips chips{};
        chips.set_chipset(chipset);
        chips.reset();
        chips.write_word(CustomChips::BPLCON3, 0xFFFF);
        CHECK_EQ(word(chips.bplcon3()), aga ? 0xFEF7u : ecs ? 0x0C37u : 0x0C00u);
        chips.write_word(CustomChips::BPLCON3, 0x0020);
        CHECK(!chips.border_blank());
        chips.write_word(CustomChips::BPLCON0, 0x0201);
        CHECK_EQ(chips.border_blank(), ecs);
        chips.write_word(CustomChips::BPLCON3, 0x0000);
        CHECK(!chips.border_blank());
    }
}

}  // namespace

int main() {
    vposr_reports_id_long_frame_and_v8();
    vhposr_holds_line_and_hpos();
    deniseid_is_fc();
    the_chip_set_names_its_chips();
    ocs_has_no_ecs_registers();
    beamcon0_resets_to_the_machines_standard();
    colour_levels_convert();
    aga_registers_start_as_old_programs_need();
    ocs_and_ecs_have_no_aga_registers();
    colour_writes_set_both_nibbles();
    aga_colour_writes_go_by_bank_and_loct();
    aga_colours_read_back();
    ecs_ignores_the_bank();
    pulled_up_inputs_read_high();
    dmacon_sets_clears_and_masks();
    interrupt_and_audio_registers_mirror_and_mask();
    sprite_registers_keep_their_words_and_arm();
    wide_sprite_data_takes_a_written_word();
    sprite_words_follow_spagem_and_spr32();
    aga_has_eight_plane_pointers();
    aga_keeps_every_scroll_bit_and_killehb();
    unmodelled_registers_and_writes_do_nothing();
    big_blits_need_an_ecs_agnus();
    diwhigh_gives_the_window_its_high_bits();
    ecs_bplcon3_holds_the_border_bits();
    return check::finish("test_custom_chips");
}
