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

#include "hardware/amiga_hardware.hpp"
#include "check.hpp"

using namespace hombre;

namespace {

struct FakeClock {
    u64 now = 0;
    u64 step = 0;
    u32 calls = 0;

    static u64 read(void* ctx) {
        FakeClock& clock = *static_cast<FakeClock*>(ctx);
        ++clock.calls;
        const u64 sampled = clock.now;
        clock.now += clock.step;
        return sampled;
    }
};

// A PAL line is 227 colour clocks, just under 64 us, and a frame 313 lines.
constexpr u64 kLineUs = 64;
constexpr u64 kFrameUs = 20032;

struct Rig {
    FakeClock clock;
    VideoTiming timing{};
    AmigaHardware hardware;

    explicit Rig(VideoStandard standard = VideoStandard::Pal) {
        timing.init(FakeClock::read, &clock, standard);
        hardware.init(timing, FakeClock::read, &clock);
    }
};

void beam_reads_follow_the_clock() {
    Rig r;
    r.clock.now = 300 * kLineUs + 32;
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0xA001u);
    CHECK_EQ(r.hardware.read(0xDFF006, 2), 0x2C71u);

    // Two frames and seven lines in, after the beam has wrapped twice. The
    // lines run a little short of 64 us, so the beam is 114 colour clocks in.
    r.clock.now = 2 * kFrameUs + 7 * kLineUs + 32;
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0xA000u);
    CHECK_EQ(r.hardware.read(0xDFF006, 2), 0x0772u);

    r.clock.now = 256 * kLineUs;
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0xA001u);
    CHECK_EQ(r.hardware.read(0xDFF006, 2), 0x0000u);
}

void vposr_holds_id_long_frame_and_v8() {
    Rig r;
    r.clock.now = 0;
    const u32 vposr = r.hardware.read(0xDFF004, 2);
    CHECK((vposr & CustomChips::kLongFrame) != 0);
    CHECK_EQ((vposr >> 8) & 0x7Fu, 0x20u);
    CHECK_EQ(vposr & 1u, 0u);

    r.clock.now = 300 * kLineUs;
    CHECK_EQ(r.hardware.read(0xDFF004, 2) & 1u, 1u);
}

void long_beam_read_is_consistent_and_samples_once() {
    Rig r;
    r.clock.now = 300 * kLineUs + 32;
    r.clock.step = kLineUs;
    const u32 value = r.hardware.read(0xDFF004, 4);
    CHECK_EQ(r.clock.calls, 1u);
    CHECK_EQ(value >> 16, 0xA001u);
    CHECK_EQ(value & 0xFFFFu, 0x2C71u);
}

void deniseid_is_fc() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xDFF07C, 2), 0x00FCu);
    CHECK_EQ(r.hardware.read(0xDFF07C, 1), 0x00u);
    CHECK_EQ(r.hardware.read(0xDFF07D, 1), 0xFCu);
}

void set_clear_registers_and_masks() {
    Rig r;
    r.hardware.write(0xDFF096, 2, CustomChips::kSetClear | 0x0037u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x0037u);

    r.hardware.write(0xDFF096, 2, CustomChips::kSetClear | 0x0F00u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x0737u);

    r.hardware.write(0xDFF096, 2, 0x0700u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x0037u);

    r.hardware.write(0xDFF09A, 2, CustomChips::kSetClear | 0x4001u);
    CHECK_EQ(r.hardware.read(0xDFF01C, 2), 0x4001u);

    r.hardware.write(0xDFF09C, 2, CustomChips::kSetClear | 0x0010u);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2), 0x0010u);

    r.hardware.write(0xDFF09E, 2, CustomChips::kSetClear | 0x0800u);
    CHECK_EQ(r.hardware.read(0xDFF010, 2), 0x0800u);
}

void custom_byte_reads_pick_the_matching_half() {
    Rig r;
    r.hardware.write(0xDFF096, 2, CustomChips::kSetClear | 0x0102u);
    CHECK_EQ(r.hardware.read(0xDFF002, 1), 0x01u);
    CHECK_EQ(r.hardware.read(0xDFF003, 1), 0x02u);
}

void custom_byte_write_duplicates_the_byte() {
    Rig r;
    r.hardware.write(0xDFF096, 2, CustomChips::kSetClear | 0x00FFu);
    // 0x81 becomes 0x8181, whose bit 15 sets the 0x0181 bits below it.
    r.hardware.write(0xDFF097, 1, 0x81u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x01FFu);
    // 0x01 becomes 0x0101, which clears those bits again.
    r.hardware.write(0xDFF096, 1, 0x01u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x00FEu);
}

void long_write_is_two_word_writes() {
    Rig r;
    const u32 value = static_cast<u32>(CustomChips::kSetClear | 0x0037u) << 16;
    r.hardware.write(0xDFF096, 4, value);
    CHECK_EQ(r.clock.calls, 1u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2), 0x0037u);
}

void cia_a_and_b_decode_by_parity() {
    Rig r;
    // 0xBFE001 is CIA-A PRA. Bits 2 to 7 are pulled up, so it reads 0xFC plus
    // the two bits that were written.
    CHECK_EQ(r.hardware.read(0xBFE001, 1), 0xFCu);
    r.hardware.write(0xBFE001, 1, 0x02u);
    CHECK_EQ(r.hardware.read(0xBFE001, 1), 0xFEu);

    // 0xBFE101 is CIA-A register 1, a plain shadow.
    r.hardware.write(0xBFE101, 1, 0x77u);
    CHECK_EQ(r.hardware.read(0xBFE101, 1), 0x77u);

    // 0xBFD000 is CIA-B PRA. Bits 0 to 5 are pulled up; bits 6 and 7 read back
    // what was written.
    CHECK_EQ(r.hardware.read(0xBFD000, 1), 0x3Fu);
    r.hardware.write(0xBFD000, 1, 0x80u);
    CHECK_EQ(r.hardware.read(0xBFD000, 1), 0xBFu);
}

void unselected_byte_lanes_read_zero() {
    Rig r;
    r.hardware.write(0xBFF000, 1, 0x55u);
    CHECK_EQ(r.hardware.read(0xBFF000, 1), 0u);
    r.hardware.write(0xBFF001, 1, 0x55u);
    CHECK_EQ(r.hardware.read(0xBFF001, 1), 0u);
}

void word_access_uses_both_cia_chips() {
    Rig r;
    r.hardware.write(0xBFC100, 2, 0x1234u);
    CHECK_EQ(r.hardware.read(0xBFC100, 1), 0x12u);
    CHECK_EQ(r.hardware.read(0xBFC101, 1), 0x34u);
    CHECK_EQ(r.hardware.read(0xBFC100, 2), 0x1234u);
}

void tod_registers_decode_at_their_addresses() {
    Rig r;
    // 0xBFEA01 is CIA-A TODHI, the high byte of the time of day.
    r.hardware.write(0xBFEA01, 1, 0x12u);
    CHECK_EQ(r.hardware.read(0xBFEA01, 1), 0x12u);

    // 0xBFD800 is CIA-B TODLO, the low byte of the time of day.
    r.hardware.write(0xBFD800, 1, 0x34u);
    CHECK_EQ(r.hardware.read(0xBFD800, 1), 0x34u);
}

void unmodelled_addresses_read_zero() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xC00000, 1), 0u);
    CHECK_EQ(r.hardware.read(0xF00000, 2), 0u);
    CHECK_EQ(r.hardware.read(0xDFF800, 2), 0u);
    r.hardware.write(0xC00000, 4, 0xFFFFFFFFu);
    CHECK_EQ(r.hardware.read(0xC00000, 4), 0u);
}

void accesses_near_the_end_are_bounded() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xFFFFFE, 1), 0u);
    CHECK_EQ(r.hardware.read(0xFFFFFE, 2), 0u);
    CHECK_EQ(r.hardware.read(0xFFFFFC, 4), 0u);
    CHECK_EQ(r.hardware.read(0xDFFFFE, 2), 0u);
    r.hardware.write(0xFFFFFC, 4, 0x12345678u);
    CHECK_EQ(r.hardware.read(0xFFFFFC, 4), 0u);
}

// An NTSC machine has an NTSC Agnus and frames of 263 lines.
void an_ntsc_machine_answers_as_one() {
    Rig r(VideoStandard::Ntsc);
    CHECK_EQ((r.hardware.read(0xDFF004, 2) >> 8) & 0x7Fu, 0x30u);
    // 262 lines of 63.6 us in, the last line of the frame.
    r.clock.now = 16700;
    CHECK_EQ(r.hardware.read(0xDFF004, 2) & 1u, 1u);
    CHECK_EQ(r.hardware.read(0xDFF006, 1), 262u - 256u);
    r.clock.now = 16716;
    CHECK_EQ(r.hardware.read(0xDFF004, 2) & 1u, 0u);
    CHECK_EQ(r.hardware.read(0xDFF006, 1), 0u);
    // A second of CIA-B time of day is 15734 lines, $3D76.
    r.clock.now = 1000000;
    CHECK_EQ(r.hardware.read(0xBFDA00, 1), 0x00u);
    CHECK_EQ(r.hardware.read(0xBFD900, 1), 0x3Du);
    CHECK_EQ(r.hardware.read(0xBFD800, 1), 0x76u);
}

// A change of standard carries the time of day counters over: they go on
// from where they were, at the new rate.
void time_of_day_survives_a_change_of_standard() {
    Rig r;
    r.clock.now = 1000000;
    // PAL: 49 frames and 15625 lines, $3D09, in the first second.
    CHECK_EQ(r.hardware.read(0xBFE801, 1), 49u);
    CHECK_EQ(r.hardware.read(0xBFD800, 1), 0x09u);
    CHECK(r.timing.select(VideoStandard::Ntsc));
    CHECK_EQ(r.hardware.read(0xBFE801, 1), 49u);
    CHECK_EQ(r.hardware.read(0xBFD800, 1), 0x09u);
    CHECK_EQ((r.hardware.read(0xDFF004, 2) >> 8) & 0x7Fu, 0x30u);
    CHECK_EQ(r.hardware.read(0xDFF006, 2), 0u);
    // Another second at NTSC rates: 59 frames and 15734 lines more.
    r.clock.now = 2000000;
    CHECK_EQ(r.hardware.read(0xBFE801, 1), 49u + 59u);
    CHECK_EQ(r.hardware.read(0xBFD900, 1), ((15625u + 15734u) >> 8) & 0xFFu);
    CHECK_EQ(r.hardware.read(0xBFD800, 1), (15625u + 15734u) & 0xFFu);
}

void polling_vhpos_terminates_with_an_advancing_clock() {
    Rig r;
    r.clock.step = kLineUs;
    u32 polls = 0;
    while (r.hardware.read(0xDFF006, 1) != 1u) {
        ++polls;
        CHECK(polls < 1000u);
    }
    CHECK(r.clock.calls >= 2u);
}

// The last 512 KiB show the memory under them, as a ROM does, and ignore
// writes; the CIAs below them are untouched.
void the_rom_range_shows_its_memory_and_ignores_writes() {
    Rig r;
    static u8 image[kHardwareEnd - kRomStart];
    for (u32 i = 0; i < sizeof image; ++i) {
        image[i] = static_cast<u8>(i * 7 + 3);
    }
    CHECK_EQ(r.hardware.read(kRomStart, 1), 0u);
    r.hardware.set_rom(image);
    CHECK_EQ(r.hardware.read(kRomStart, 1), image[0]);
    CHECK_EQ(r.hardware.read(kRomStart + 1, 1), image[1]);
    CHECK_EQ(r.hardware.read(kRomStart + 4, 2), static_cast<u32>(image[4] << 8 | image[5]));
    CHECK_EQ(r.hardware.read(kRomStart + 8, 4),
             static_cast<u32>(image[8] << 24 | image[9] << 16 | image[10] << 8 | image[11]));
    CHECK_EQ(r.hardware.read(kHardwareEnd - 1, 1), image[sizeof image - 1]);
    // A long at the end reads past it: zero there.
    CHECK_EQ(r.hardware.read(kHardwareEnd - 2, 4) & 0xFFFFu, 0u);
    r.hardware.write(kRomStart, 1, 0xFF);
    CHECK_EQ(r.hardware.read(kRomStart, 1), image[0]);
    CHECK_EQ(r.hardware.read(kRomStart - 1, 1), 0u);
    CHECK_EQ(r.hardware.read(0xBFE001, 1), 0xFCu);
}

// The copper's and the display's registers are write-only: they read zero
// and keep what was written for the copper and the display to use.
void copper_and_display_registers_keep_what_was_written() {
    Rig r;
    r.hardware.write(0xDFF080, 4, 0x00012340u);
    r.hardware.write(0xDFF084, 2, 0x0002u);
    r.hardware.write(0xDFF086, 2, 0x5670u);
    r.hardware.write(0xDFF02E, 2, 0x0002u);
    r.hardware.write(0xDFF100, 2, 0x0200u);
    r.hardware.write(0xDFF08E, 2, 0x2C81u);
    r.hardware.write(0xDFF090, 2, 0xF4C1u);
    r.hardware.write(0xDFF180, 2, 0x0F00u);
    r.hardware.write(0xDFF1BE, 2, 0x00F0u);
    CustomChips& custom = r.hardware.custom();
    CHECK_EQ(custom.cop1lc(), 0x00012340u);
    CHECK_EQ(custom.cop2lc(), 0x00025670u);
    CHECK_EQ(custom.copcon(), 0x0002u);
    CHECK_EQ(custom.bplcon0(), 0x0200u);
    CHECK_EQ(custom.diwstrt(), 0x2C81u);
    CHECK_EQ(custom.diwstop(), 0xF4C1u);
    CHECK_EQ(custom.colour(0), 0x0F00u);
    CHECK_EQ(custom.colour(31), 0x00F0u);
    CHECK_EQ(r.hardware.read(0xDFF080, 4), 0u);
    CHECK_EQ(r.hardware.read(0xDFF180, 2), 0u);
    // Colour registers hold 12 bits.
    r.hardware.write(0xDFF182, 2, 0xFFFFu);
    CHECK_EQ(custom.colour(1), 0x0FFFu);
}

// CIA-A port A bit 6 is the left button of the mouse in port 1, low while
// it is held.
void the_left_button_shows_on_cia_a_port_a() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0x40u);
    r.hardware.set_left_button(true);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0u);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0xBCu, 0xBCu);
    r.hardware.set_left_button(false);
    CHECK_EQ(r.hardware.read(0xBFE001, 1), 0xFCu);
}

// POTGOR bit 10 is the right button of the mouse in port 1, low while it is
// held.
void the_right_button_shows_in_potgor() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xDFF016, 2), 0xFF00u);
    r.hardware.set_right_button(true);
    CHECK_EQ(r.hardware.read(0xDFF016, 2) & CustomChips::kPotgorRightButton, 0u);
    CHECK_EQ(r.hardware.read(0xDFF016, 1), 0xFBu);
    CHECK_EQ(r.hardware.read(0xDFF016, 2), 0xFB00u);
    r.hardware.set_right_button(false);
    CHECK_EQ(r.hardware.read(0xDFF016, 2), 0xFF00u);
}

// VERTB is raised once a frame, stays raised until cleared, and may be set
// by software besides.
void vertical_blank_request_follows_the_frames() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank, 0u);

    r.clock.now = kFrameUs;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank,
             static_cast<u32>(CustomChips::kVerticalBlank));
    r.clock.now = 3 * kFrameUs;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank,
             static_cast<u32>(CustomChips::kVerticalBlank));

    // Cleared in frame 3, it stays clear there and comes back with frame 4.
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank, 0u);
    r.clock.now = 3 * kFrameUs + kLineUs;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank, 0u);
    r.clock.now = 4 * kFrameUs;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kVerticalBlank,
             static_cast<u32>(CustomChips::kVerticalBlank));

    // Software sets it at once with the set form of INTREQ and clears it
    // with the clear form. It is in the low byte, 0xDFF01F.
    r.hardware.write(0xDFF09C, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kVerticalBlank));
    CHECK_EQ(r.hardware.read(0xDFF01E, 1), 0u);
    CHECK_EQ(r.hardware.read(0xDFF01F, 1),
             static_cast<u32>(CustomChips::kVerticalBlank));
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    CHECK_EQ(r.hardware.read(0xDFF01F, 1), 0u);
}

// The display registers hold only their own bits, as the chips do.
void display_registers_store_with_their_masks() {
    Rig r;
    CustomChips& custom = r.hardware.custom();

    r.hardware.write(0xDFF092, 2, 0xFFFFu);
    CHECK_EQ(custom.ddfstrt(), 0x00FCu);
    r.hardware.write(0xDFF094, 2, 0x1234u);
    CHECK_EQ(custom.ddfstop(), 0x0034u);
    r.hardware.write(0xDFF102, 2, 0xFFFFu);
    CHECK_EQ(custom.bplcon1(), 0x00FFu);
    r.hardware.write(0xDFF104, 2, 0xFFFFu);
    CHECK_EQ(custom.bplcon2(), 0x7CFFu);
    r.hardware.write(0xDFF108, 2, 0xFFFFu);
    CHECK_EQ(custom.bpl1mod(), 0xFFFEu);
    r.hardware.write(0xDFF10A, 2, 0x0005u);
    CHECK_EQ(custom.bpl2mod(), 0x0004u);
    r.hardware.write(0xDFF1DC, 2, 0xFFFFu);
    CHECK_EQ(custom.beamcon0(), 0x1FFFu);

    // The pointers are even and written as a high and a low word.
    for (u32 plane = 0; plane < CustomChips::kBitplanes; ++plane) {
        r.hardware.write(0xDFF0E0 + plane * 4, 4, 0x00012345u);
        CHECK_EQ(custom.bplpt(plane), 0x00012344u);
    }
}

}  // namespace

int main() {
    copper_and_display_registers_keep_what_was_written();
    the_left_button_shows_on_cia_a_port_a();
    the_right_button_shows_in_potgor();
    vertical_blank_request_follows_the_frames();
    display_registers_store_with_their_masks();
    beam_reads_follow_the_clock();
    vposr_holds_id_long_frame_and_v8();
    long_beam_read_is_consistent_and_samples_once();
    deniseid_is_fc();
    set_clear_registers_and_masks();
    custom_byte_reads_pick_the_matching_half();
    custom_byte_write_duplicates_the_byte();
    long_write_is_two_word_writes();
    cia_a_and_b_decode_by_parity();
    unselected_byte_lanes_read_zero();
    word_access_uses_both_cia_chips();
    tod_registers_decode_at_their_addresses();
    unmodelled_addresses_read_zero();
    accesses_near_the_end_are_bounded();
    an_ntsc_machine_answers_as_one();
    time_of_day_survives_a_change_of_standard();
    polling_vhpos_terminates_with_an_advancing_clock();
    the_rom_range_shows_its_memory_and_ignores_writes();
    return check::finish("test_amiga_hardware");
}
