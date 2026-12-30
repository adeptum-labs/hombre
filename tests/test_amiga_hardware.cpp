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

#include <vector>

#include "hardware/amiga_hardware.hpp"
#include "check.hpp"
#include "stick_bits.hpp"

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
// A double-sided, 80-cylinder ADF image.
constexpr u32 kDiskBytes = 901120;

// JOY1DAT and JOY0DAT as a stick reads.
u32 joy_word(bool up, bool down, bool left, bool right) {
    return CustomChips::stick_word(up, down, left, right);
}

struct Rig {
    FakeClock clock;
    VideoTiming timing{};
    AmigaHardware hardware{};
    std::vector<u8> memory = std::vector<u8>(0x10000);

    explicit Rig(VideoStandard standard = VideoStandard::Pal) {
        timing.init(FakeClock::read, &clock, standard);
        hardware.init(timing, FakeClock::read, &clock);
        hardware.set_chip_memory(memory.data(), static_cast<u32>(memory.size()));
    }

    void put(u32 at, u16 word) {
        memory[at] = static_cast<u8>(word >> 8);
        memory[at + 1] = static_cast<u8>(word);
    }

    u16 get(u32 at) const {
        return static_cast<u16>(memory[at] << 8 | memory[at + 1]);
    }
};

// A loader's bset and bclr of a line of CIA-B port B.
void change_port_b(Rig& r, u8 bit, bool high) {
    const u8 value = static_cast<u8>(r.hardware.read(0xBFD100, 1));
    const u8 changed = high ? static_cast<u8>(value | bit) : static_cast<u8>(value & ~bit);
    r.hardware.write(0xBFD100, 1, changed);
}

// A second into the clock, where the E clock count is 709379 and every ten
// microseconds after it are seven more.
constexpr u64 kSecond = 1000000;
constexpr u64 kTenMicroseconds = 10;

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

// The chips start with BEAMCON0's bit for the standard the timing has.
void the_chips_start_with_the_timings_standard() {
    Rig pal;
    CHECK_EQ(pal.hardware.custom().beamcon0(), CustomChips::kBeamconPal);
    Rig ntsc(VideoStandard::Ntsc);
    CHECK_EQ(ntsc.hardware.custom().beamcon0(), 0u);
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

// The beam reads and DENISEID name the chips the machine was set up with,
// read at once or waited on.
void the_chip_reads_follow_the_chip_set() {
    Rig r;
    r.clock.now = 300 * kLineUs + 32;
    const auto ecs_agnus = [](u32 v) { return (v & 0x7F00u) == 0x2000u; };
    r.hardware.custom().set_chipset(Chipset::Ocs);
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0x8001u);
    CHECK_EQ(r.hardware.read(0xDFF004, 4) >> 16, 0x8001u);
    CHECK_EQ(r.hardware.read(0xDFF07C, 2), 0xFFFFu);
    CHECK_EQ(r.hardware.read(0xDFF07D, 1), 0xFFu);
    CHECK_EQ(r.hardware.steady_while(0xDFF004, 2, ecs_agnus), 0u);
    r.hardware.custom().set_chipset(Chipset::Aga);
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0xA301u);
    CHECK_EQ(r.hardware.read(0xDFF07C, 2), 0x00F8u);
    CHECK_EQ(r.hardware.steady_while(0xDFF004, 2, ecs_agnus), 0u);
    r.hardware.custom().set_chipset(Chipset::Hombre);
    CHECK_EQ(r.hardware.read(0xDFF004, 2), 0xA301u);
    CHECK_EQ(r.hardware.read(0xDFF07C, 2), 0x00F8u);
    CHECK_EQ(r.hardware.steady_while(0xDFF004, 2, ecs_agnus), 0u);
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

// A program decodes the stick from JOY1DAT: right and left are bits 1 and
// 9, down and up whether bits 0 and 8 differ from them. It does so whether
// or not a program has the chips' input.
void the_joystick_shows_in_joy1dat() {
    Rig r;
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), 0u);
    for (const bool taken : {false, true}) {
        r.hardware.set_chip_input(taken);
        for (u32 held = 0; held < 16; ++held) {
            const bool up = (held & 1) != 0;
            const bool down = (held & 2) != 0;
            const bool left = (held & 4) != 0;
            const bool right = (held & 8) != 0;
            r.hardware.set_joystick(up, down, left, right);
            const u32 value = r.hardware.read(0xDFF00C, 2);
            CHECK_EQ((value & 0x0002u) != 0, right);
            CHECK_EQ((value & 0x0200u) != 0, left);
            CHECK_EQ((((value >> 1) ^ value) & 1u) != 0, down);
            CHECK_EQ((((value >> 9) ^ (value >> 8)) & 1u) != 0, up);
        }
    }
}

// The keyboard's joystick and a link's stick share port 2: each source's
// switches are held apart and OR-ed, so one letting go leaves the other's.
void the_keyboard_and_link_sticks_share_port_2() {
    Rig r;
    r.hardware.set_chip_input(true);
    r.hardware.set_link_stick(2, static_cast<u8>(kStickUp | kStickFire));
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, false, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);

    r.hardware.set_joystick(false, false, true, false);
    r.hardware.set_joystick_fire(true);
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, true, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);

    r.hardware.set_link_stick(2, 0);
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(false, false, true, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);

    r.hardware.set_link_stick(2, static_cast<u8>(kStickUp | kStickFire));
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, true, false));
    r.hardware.set_joystick(false, false, false, false);
    r.hardware.set_joystick_fire(false);
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, false, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);

    // The second button of the link's stick in port 2 is POTGOR bit 14,
    // apart from the right button in bit 10.
    r.hardware.set_link_stick(2, kStickFire2);
    CHECK_EQ(r.hardware.read(0xDFF016, 2) & CustomChips::kPotgorSecondButton, 0u);
    CHECK_EQ(r.hardware.read(0xDFF016, 2) & CustomChips::kPotgorRightButton,
             static_cast<u32>(CustomChips::kPotgorRightButton));
    r.hardware.set_link_stick(2, 0);
    CHECK_EQ(r.hardware.read(0xDFF016, 2), static_cast<u32>(CustomChips::kPotgorIdle));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0x80u);
}

// A stick the link plugs into port 1 shows in JOY0DAT in place of the
// mouse's counters, which keep counting underneath for when it is unplugged.
void a_plugged_port_1_link_stick_shows_on_joy0dat() {
    Rig r;
    r.hardware.set_chip_input(true);
    r.hardware.move_mouse(3, -2);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFE03u);
    // Without the plug bit the link's switches leave the mouse's counters be.
    r.hardware.set_link_stick(1, static_cast<u8>(kStickRight | kStickFire));
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFE03u);

    for (u32 held = 0; held < 16; ++held) {
        const bool up = (held & 1) != 0;
        const bool down = (held & 2) != 0;
        const bool left = (held & 4) != 0;
        const bool right = (held & 8) != 0;
        const u8 bits = static_cast<u8>(kStickPlugged | (up ? kStickUp : 0) |
                                        (down ? kStickDown : 0) | (left ? kStickLeft : 0) |
                                        (right ? kStickRight : 0));
        r.hardware.set_link_stick(1, bits);
        CHECK_EQ(r.hardware.read(0xDFF00A, 2), joy_word(up, down, left, right));
    }

    // A centred stick reads zero while the mouse counts on underneath.
    r.hardware.set_link_stick(1, kStickPlugged);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    r.hardware.move_mouse(1, 0);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    r.hardware.set_link_stick(1, 0);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFE04u);
}

// The stick in port 1 shares the mouse's button lines: CIA-A port A bit 6 is
// low for the mouse's left button or the stick's fire, POTGOR bit 10 for the
// mouse's right button or the stick's second button.
void the_port_1_link_stick_shares_the_mouse_buttons() {
    Rig r;
    r.hardware.set_chip_input(true);
    r.hardware.set_left_button(true);
    r.hardware.set_link_stick(1, static_cast<u8>(kStickPlugged | kStickFire));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0u);
    r.hardware.set_left_button(false);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0u);
    r.hardware.set_link_stick(1, kStickPlugged);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0x40u);

    r.hardware.set_right_button(true);
    r.hardware.set_link_stick(1, static_cast<u8>(kStickPlugged | kStickFire2));
    CHECK_EQ(r.hardware.read(0xDFF016, 2) & CustomChips::kPotgorRightButton, 0u);
    r.hardware.set_right_button(false);
    CHECK_EQ(r.hardware.read(0xDFF016, 2) & CustomChips::kPotgorRightButton, 0u);
    r.hardware.set_link_stick(1, kStickPlugged);
    CHECK_EQ(r.hardware.read(0xDFF016, 2), static_cast<u32>(CustomChips::kPotgorIdle));
}

// A link's stick in port 2 always reaches the lines; one in port 1 only while
// a program has the chips' input, as the mouse does. The hook hears of a real
// change alone, and other ports are ignored.
void a_link_stick_in_port_1_needs_the_chip_input() {
    Rig r;
    u32 changes = 0;
    r.hardware.set_change_hook([](void* ctx) { ++*static_cast<u32*>(ctx); }, &changes);
    const u8 two = static_cast<u8>(kStickUp | kStickFire);
    const u8 one = static_cast<u8>(kStickPlugged | kStickRight | kStickFire);

    r.hardware.set_link_stick(2, two);
    r.hardware.set_link_stick(1, one);
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, false, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0x40u);
    CHECK_EQ(changes, 1u);
    CHECK_EQ(r.hardware.stick(2), two);
    CHECK_EQ(r.hardware.stick(1), one);

    r.hardware.set_chip_input(true);
    r.hardware.set_link_stick(2, two);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), joy_word(false, false, false, true));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0u);
    CHECK_EQ(changes, 2u);
    r.hardware.set_link_stick(1, one);
    r.hardware.set_link_stick(0, kStickDown);
    r.hardware.set_link_stick(3, kStickDown);
    CHECK_EQ(changes, 2u);

    r.hardware.set_chip_input(false);
    r.hardware.set_link_stick(2, two);
    CHECK_EQ(r.hardware.read(0xDFF00C, 2), joy_word(true, false, false, false));
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x40u, 0x40u);
    CHECK_EQ(changes, 3u);
    r.hardware.set_link_stick(1, kStickRight);
    CHECK_EQ(r.hardware.stick(1), u8{0});
}

// A program reads the joystick once it reads JOY1DAT, a word or either
// byte of it, with the chips its own: the mouse's JOY0DAT is not the
// joystick, and the reads end with the chips given back.
void a_read_of_joy1dat_reads_the_joystick() {
    Rig r;
    r.hardware.read(0xDFF00C, 2);
    CHECK(!r.hardware.joystick_read());
    r.hardware.set_chip_input(true);
    r.hardware.read(0xDFF00A, 2);
    CHECK(!r.hardware.joystick_read());
    r.hardware.read(0xDFF00D, 1);
    CHECK(r.hardware.joystick_read());
    r.hardware.set_chip_input(true);
    CHECK(r.hardware.joystick_read());
    r.hardware.set_chip_input(false);
    CHECK(!r.hardware.joystick_read());
    r.hardware.set_chip_input(true);
    CHECK(!r.hardware.joystick_read());
    r.hardware.read(0xDFF00C, 2);
    CHECK(r.hardware.joystick_read());
}

// The mouse counters step each half of JOY0DAT, low byte X and high byte Y.
void the_mouse_steps_joy0dat() {
    Rig r;
    r.hardware.set_chip_input(true);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    r.hardware.move_mouse(3, -2);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFE03u);
    r.hardware.move_mouse(-5, 1);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFFFEu);
    // Given back, the mouse no longer moves the counters and the register
    // reads as no model does.
    r.hardware.set_chip_input(false);
    r.hardware.move_mouse(5, 5);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0u);
    r.hardware.set_chip_input(true);
    CHECK_EQ(r.hardware.read(0xDFF00A, 2), 0xFFFEu);
}

// The keyboard's byte is the key code rotated left and inverted, and the
// fire button is low on CIA-A port A bit 7.
void the_keyboard_and_fire_reach_cia_a() {
    Rig r;
    r.hardware.keyboard_key(0x65);
    CHECK_EQ(r.hardware.read(0xBFEC01, 1), 0u);
    r.hardware.set_chip_input(true);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0x80u);
    r.hardware.set_joystick_fire(true);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0u);
    r.hardware.set_joystick_fire(false);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x80u, 0x80u);

    r.hardware.write(0xBFED01, 1,
                     static_cast<u32>(Cia::kSetClear | Cia::kIcrSerial));
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u32>(CustomChips::kMasterEnable |
                                      CustomChips::kPortsInterrupt));
    r.hardware.keyboard_key(0x65);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kPortsInterrupt,
             static_cast<u32>(CustomChips::kPortsInterrupt));
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0x88u);
    CHECK_EQ(r.hardware.read(0xBFEC01, 1), 0x35u);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kPortsInterrupt, 0u);
}

// For the CIA resources: CIA-A's line asks now while a key waits and
// INTENA lets PORTS through, not once the key is read, and a running timer
// says when it will ask.
void the_cia_lines_say_when_they_ask() {
    Rig r;
    r.hardware.set_chip_input(true);
    r.hardware.write(0xBFED01, 1, static_cast<u32>(Cia::kSetClear | Cia::kIcrSerial));
    r.hardware.write(0xDFF09A, 2, static_cast<u32>(CustomChips::kPortsInterrupt));
    r.hardware.keyboard_key(0x65);
    VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.cia_line_due_us(now, 0), ~0ull);
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u32>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                                      CustomChips::kPortsInterrupt |
                                      CustomChips::kExternalInterrupt));
    CHECK_EQ(r.hardware.cia_line_due_us(now, 0), 0ull);
    CHECK_EQ(r.hardware.cia_line_due_us(now, 1), ~0ull);
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0x88u);
    CHECK_EQ(r.hardware.read(0xBFEC01, 1), 0x35u);
    CHECK_EQ(r.hardware.cia_line_due_us(now, 0), ~0ull);

    // Timer A of CIA-B, 7093 E clocks from now, one shot.
    r.hardware.write(0xBFDD00, 1, static_cast<u32>(Cia::kSetClear | 0x01));
    r.hardware.write(0xBFD400, 1, 7093u & 0xFF);
    r.hardware.write(0xBFD500, 1, 7093u >> 8);
    r.hardware.write(0xBFDE00, 1, 0x19u);
    now = r.timing.at(r.clock.now);
    const u64 due = r.hardware.cia_line_due_us(now, 1);
    CHECK(due > r.clock.now && due < r.clock.now + 20000);
    r.clock.now = due;
    CHECK_EQ(r.hardware.cia_line_due_us(r.timing.at(r.clock.now), 1), 0ull);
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
    for (u32 plane = 0; plane < CustomChips::kOcsBitplanes; ++plane) {
        r.hardware.write(0xDFF0E0 + plane * 4, 4, 0x00012345u);
        CHECK_EQ(custom.bplpt(plane), 0x00012344u);
    }
}

// CIA-A's timer A counts the E clock down from the latch its high byte
// loads, and the low byte reads the count.
void cia_timer_a_counts_e_clocks() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x10);  // TALO
    r.hardware.write(0xBFE501, 1, 0x00);  // TAHI loads the stopped timer
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x10u);
    r.hardware.write(0xBFEE01, 1, 0x01);  // CRA START
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x09u);
    r.clock.now = kSecond + 2 * kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x02u);
    CHECK_EQ(r.hardware.read(0xBFE501, 1), 0u);
}

// The LOAD strobe of CRA puts the latch into the counter again.
void cia_timer_load_strobe_reloads_the_latch() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x10);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x01);  // CRA START
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x09u);
    r.hardware.write(0xBFEE01, 1, 0x11);  // CRA LOAD | START
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x10u);
}

// Underflow sets ICR's timer A bit, and reading ICR gives it and clears it.
void cia_timer_underflow_reaches_icr() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x03);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x01);
    r.hardware.write(0xBFED01, 1, 0x81);  // ICR: enable timer A
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0x81u);
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0u);
    // Continuous mode reloaded the latch at the underflow three clocks ago.
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0u);
}

// A source that is not enabled still shows in ICR, without the request bit.
void cia_icr_shows_a_source_that_is_not_enabled() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x03);
    r.hardware.write(0xBFEE01, 1, 0x08);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0x01u);
}

// A one-shot timer starts as its high byte is written and stops with the
// latch loaded again.
void cia_timer_one_shot_stops_at_underflow() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x03);
    r.hardware.write(0xBFEE01, 1, 0x08);  // CRA one-shot
    r.hardware.write(0xBFE501, 1, 0x00);
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFE401, 1), 0x03u);
    CHECK_EQ(r.hardware.read(0xBFE501, 1), 0u);
    CHECK_EQ(r.hardware.read(0xBFEE01, 1) & 0x01u, 0u);
}

// CIA-B's timer B counts E clocks the same way, with ICR bit 1.
void cia_timer_b_counts_e_clocks() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFD600, 1, 0x05);  // TBLO
    r.hardware.write(0xBFD700, 1, 0x00);  // TBHI
    CHECK_EQ(r.hardware.read(0xBFD600, 1), 0x05u);
    r.hardware.write(0xBFDF00, 1, 0x01);  // CRB START
    r.hardware.write(0xBFDD00, 1, 0x82);  // ICR: enable timer B
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xBFD600, 1), 0x04u);
    CHECK_EQ(r.hardware.read(0xBFDD00, 1), 0x82u);
}

// Asking whether the CIA requests an interrupt leaves the request pending.
void a_cia_reports_its_request_without_clearing_it() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x01);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x01);
    r.hardware.write(0xBFED01, 1, 0x81);
    r.clock.now = kSecond + kTenMicroseconds;
    const u64 eclocks = r.timing.at(r.clock.now).eclocks;
    CHECK(r.hardware.cia_a().requesting(eclocks));
    CHECK(r.hardware.cia_a().requesting(eclocks));
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0x81u);
}

// INTREQR shows EXTER while CIA-B requests and PORTS while CIA-A does;
// clearing the bit in INTREQ does not take it away, reading ICR does.
void intreqr_shows_the_cias_requests() {
    Rig r;
    r.clock.now = kSecond;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2008u, 0u);
    r.hardware.write(0xBFDD00, 1, 0x81);  // CIA-B ICR: enable timer A
    r.hardware.write(0xBFDE00, 1, 0x08);  // CRA one-shot
    r.hardware.write(0xBFD400, 1, 0x03);  // TALO
    r.hardware.write(0xBFD500, 1, 0x00);  // TAHI starts it
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2000u, 0u);
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2008u, 0x2000u);
    CHECK_EQ(r.hardware.read(0xDFF01F, 1) & 0x08u, 0u);
    r.hardware.write(0xDFF09C, 2, 0x2000);  // INTREQ clear EXTER
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2000u, 0x2000u);
    CHECK_EQ(r.hardware.read(0xBFDD00, 1), 0x81u);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2000u, 0u);

    r.hardware.write(0xBFE401, 1, 0x01);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x01);
    r.hardware.write(0xBFED01, 1, 0x81);
    r.clock.now = kSecond + 2 * kTenMicroseconds;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2008u, 0x0008u);
}

// The blitter starts through the registers the processor writes, and says
// how it went in DMACONR and INTREQ.
void the_blitter_runs_from_cpu_writes() {
    Rig r;
    r.put(0x100, 0x1234);
    r.put(0x102, 0xABCD);
    r.hardware.write(0xDFF050, 2, 0x0000);  // BLTAPTH
    r.hardware.write(0xDFF052, 2, 0x0100);  // BLTAPTL
    r.hardware.write(0xDFF054, 2, 0x0000);  // BLTDPTH
    r.hardware.write(0xDFF056, 2, 0x0200);  // BLTDPTL
    r.hardware.write(0xDFF040, 2, 0x09F0);  // A to D
    r.hardware.write(0xDFF044, 4, 0xFFFFFFFFu);  // both word masks
    r.hardware.write(0xDFF058, 2, 0x0042);  // 2 words, 1 line
    CHECK_EQ(r.get(0x200), 0x1234u);
    CHECK_EQ(r.get(0x202), 0xABCDu);
    CHECK_EQ(r.hardware.read(0xDFF002, 2) & CustomChips::kBlitterZero, 0u);
    // Two A to D words take the chips four colour clocks, about 1.1 us.
    r.clock.now = 2;
    CHECK_EQ(r.hardware.read(0xDFF002, 2) & 0x4000u, 0u);  // BBUSY
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kBlitterInterrupt,
             static_cast<u32>(CustomChips::kBlitterInterrupt));

    r.hardware.write(0xDFF054, 2, 0x0000);  // BLTDPTH
    r.hardware.write(0xDFF056, 2, 0x0200);  // BLTDPTL
    r.hardware.write(0xDFF040, 2, 0x0100);  // D only, minterm 0
    r.hardware.write(0xDFF058, 2, 0x0042);
    CHECK_EQ(r.get(0x200), 0u);
    CHECK_EQ(r.get(0x202), 0u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2) & CustomChips::kBlitterZero,
             static_cast<u32>(CustomChips::kBlitterZero));
}

// Writes a blit of rows by words with con0 to D at 0x1000 at the rig's time.
void start_cpu_blit(Rig& r, u16 con0, u32 rows, u32 words) {
    r.hardware.write(0xDFF054, 4, 0x1000);  // BLTDPT
    r.hardware.write(0xDFF040, 2, con0);
    r.hardware.write(0xDFF042, 2, 0);
    r.hardware.write(0xDFF066, 2, 0);  // BLTDMOD
    r.hardware.write(0xDFF058, 2, (rows << 6) | words);
}

bool blitter_busy(Rig& r, u64 at) {
    r.clock.now = at;
    return (r.hardware.read(0xDFF002, 2) & 0x4000u) != 0;
}

// The processor's blit is done in memory at once, but BBUSY stays set for
// as long as the chips take over it, by the cycles a word of HRM Table 6-2
// at the standard's colour clock, so a program that times its frame by its
// blits runs at the speed it does on the machine.
void a_cpu_blit_keeps_bbusy_for_its_cycles() {
    // A clear of 400 lines of 23 words, D only: 2 cycles a word, 18400
    // colour clocks, 5187.6 us on PAL.
    Rig r;
    r.put(0x1000, 0xFFFF);
    r.clock.now = 1000;
    start_cpu_blit(r, 0x0100, 400, 23);
    CHECK_EQ(r.get(0x1000), 0u);
    CHECK(blitter_busy(r, 1000));
    CHECK(blitter_busy(r, 1000 + 5187));
    CHECK(!blitter_busy(r, 1000 + 5188));

    // 5140.3 us on NTSC.
    Rig n(VideoStandard::Ntsc);
    n.clock.now = 1000;
    start_cpu_blit(n, 0x0100, 400, 23);
    CHECK(blitter_busy(n, 1000 + 5140));
    CHECK(!blitter_busy(n, 1000 + 5141));

    // A, B, C and D take 4 cycles a word: 18 lines of 2 words are 144
    // colour clocks, 40.6 us.
    r.clock.now = 20000;
    start_cpu_blit(r, 0x0FCA, 18, 2);
    CHECK(blitter_busy(r, 20000 + 40));
    CHECK(!blitter_busy(r, 20000 + 41));

    // B and D take 3 and A and C 2, whatever the minterm.
    r.clock.now = 30000;
    start_cpu_blit(r, 0x05CC, 100, 10);
    CHECK(blitter_busy(r, 30000 + 845));
    CHECK(!blitter_busy(r, 30000 + 846));
    r.clock.now = 40000;
    start_cpu_blit(r, 0x0A00, 100, 10);
    CHECK(blitter_busy(r, 40000 + 563));
    CHECK(!blitter_busy(r, 40000 + 564));
}

// A processor's blit is done in memory as BLTSIZE is written, but its BLIT
// request comes as the chips end it: a level 3 handler that starts the next
// blit of a queue and then acknowledges BLIT gets the next one's request
// all the same, and a wait for it halts until then.
void a_cpu_blit_requests_blit_as_it_ends() {
    // 18 lines of 2 words with A, B, C and D: 40.6 us on PAL.
    Rig r;
    r.clock.now = 20000;
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                                      CustomChips::kBlitterInterrupt));
    start_cpu_blit(r, 0x0FCA, 18, 2);
    r.hardware.write(0xDFF09C, 2, CustomChips::kBlitterInterrupt);  // acknowledged
    VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0);
    CHECK_EQ(r.hardware.next_timed_request_us(now), 20041ull);
    const auto blit_clear = [](u32 v) { return (v & CustomChips::kBlitterInterrupt) == 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF01E, 2, blit_clear), 20041ull);
    r.clock.now = 20040;
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kBlitterInterrupt, 0u);
    r.clock.now = 20041;
    now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kBlitterInterrupt);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kBlitterInterrupt,
             static_cast<u32>(CustomChips::kBlitterInterrupt));

    // Acknowledged after its end, it stays off: the request came once.
    r.hardware.write(0xDFF09C, 2, CustomChips::kBlitterInterrupt);
    r.clock.now = 30000;
    now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0);
    CHECK_EQ(r.hardware.next_timed_request_us(now), ~0ull);
    // Past its end the request shows, but only a read or the interrupt
    // that delivers it raises it: an acknowledge that the host's own delay
    // put after the end, with neither between, leaves it.
    start_cpu_blit(r, 0x0FCA, 18, 2);
    r.clock.now = 30041;
    now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kBlitterInterrupt);
    r.hardware.write(0xDFF09C, 2, CustomChips::kBlitterInterrupt);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kBlitterInterrupt);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kBlitterInterrupt,
             static_cast<u32>(CustomChips::kBlitterInterrupt));
    r.hardware.write(0xDFF09C, 2, CustomChips::kBlitterInterrupt);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0);
}

// A processor's line is drawn at once, keeps BBUSY set for 4 colour clocks
// a pixel, HRM's eight ticks, and requests BLIT as it ends. One the copper
// starts requests BLIT as its last pixel runs.
void a_cpu_line_keeps_bbusy_for_its_pixels() {
    const auto line_registers = [](Rig& r) {
        r.hardware.write(0xDFF074, 2, 0x8000);      // BLTADAT
        r.hardware.write(0xDFF072, 2, 0xFFFF);      // BLTBDAT
        r.hardware.write(0xDFF044, 4, 0xFFFFFFFF);  // BLTAFWM, BLTALWM
        r.hardware.write(0xDFF048, 4, 0x1000);      // BLTCPT
        r.hardware.write(0xDFF054, 4, 0x1000);      // BLTDPT
        r.hardware.write(0xDFF052, 2, 0xFFFE);      // BLTAPTL
        r.hardware.write(0xDFF060, 2, 40);          // BLTCMOD
        r.hardware.write(0xDFF062, 2, 0);           // BLTBMOD
        r.hardware.write(0xDFF064, 2, 0);           // BLTAMOD
        r.hardware.write(0xDFF040, 2, 0x0BCA);
        r.hardware.write(0xDFF042, 2, 0x0041);  // LINE, SIGN, straight down
    };
    Rig r;
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                                      CustomChips::kBlitterInterrupt));
    line_registers(r);
    r.clock.now = 1000;
    r.hardware.write(0xDFF058, 2, (100 << 6) | 2);
    CHECK_EQ(r.get(0x1000), 0x8000u);
    CHECK_EQ(r.get(0x1000 + 99 * 40), 0x8000u);
    CHECK_EQ(r.get(0x1000 + 100 * 40), 0u);
    // 100 pixels are 400 colour clocks, 112.8 us on PAL.
    r.clock.now = 1112;
    CHECK_EQ(r.hardware.interrupt_requests(r.timing.at(r.clock.now)), 0);
    CHECK(blitter_busy(r, 1112));
    CHECK(!blitter_busy(r, 1113));
    CHECK_EQ(r.hardware.interrupt_requests(r.timing.at(r.clock.now)),
             CustomChips::kBlitterInterrupt);

    // 111.7 us on NTSC.
    Rig n(VideoStandard::Ntsc);
    line_registers(n);
    n.clock.now = 1000;
    n.hardware.write(0xDFF058, 2, (100 << 6) | 2);
    CHECK(blitter_busy(n, 1111));
    CHECK(!blitter_busy(n, 1112));

    Rig c;
    line_registers(c);
    c.hardware.custom().start_blit(bltsize_of((100 << 6) | 2));
    u32 budget = 0x100;
    CHECK(!c.hardware.custom().run_blit(budget));
    CHECK((c.hardware.custom().intreq() & CustomChips::kBlitterInterrupt) != 0);
    CHECK_EQ(c.get(0x1000 + 99 * 40), 0x8000u);
}

// A big blit keeps BBUSY for its cycles as any blit does: 1100 rows of one
// word, D only, 2200 colour clocks, 620.3 us on PAL. A long write at
// BLTSIZV writes BLTSIZH after it, and a byte at BLTCON0L's odd address
// writes the minterm. An original Agnus ignores all of it.
void a_big_blit_keeps_bbusy_for_its_cycles() {
    Rig r;
    const auto fill = [&r](u16 value) {
        for (u32 at = 0x1000; at < 0x1900; at += 2) {
            r.put(at, value);
        }
    };
    fill(0xFFFF);
    r.clock.now = 1000;
    r.hardware.write(0xDFF054, 4, 0x1000);  // BLTDPT
    r.hardware.write(0xDFF040, 2, 0x0100);
    r.hardware.write(0xDFF042, 2, 0);
    r.hardware.write(0xDFF066, 2, 0);  // BLTDMOD
    r.hardware.write(0xDFF05C, 2, 1100);  // BLTSIZV
    CHECK(!blitter_busy(r, 1000));
    r.hardware.write(0xDFF05E, 2, 1);  // BLTSIZH
    CHECK_EQ(r.get(0x1000 + 1099 * 2), 0u);
    CHECK_EQ(r.get(0x1000 + 1100 * 2), 0xFFFFu);
    CHECK(blitter_busy(r, 1000 + 620));
    CHECK(!blitter_busy(r, 1000 + 621));

    fill(0x1234);
    r.clock.now = 2000;
    r.hardware.write(0xDFF054, 4, 0x1000);
    r.hardware.write(0xDFF05B, 1, 0xFF);  // BLTCON0L: minterm $FF
    r.hardware.write(0xDFF05C, 4, (1100u << 16) | 1);
    CHECK_EQ(r.get(0x1000), 0xFFFFu);
    CHECK_EQ(r.get(0x1000 + 1099 * 2), 0xFFFFu);
    CHECK_EQ(r.get(0x1000 + 1100 * 2), 0x1234u);
    CHECK_EQ(r.hardware.read(0xDFF002, 2) & CustomChips::kBlitterZero, 0u);
    CHECK(blitter_busy(r, 2000 + 620));
    CHECK(!blitter_busy(r, 2000 + 621));

    Rig o;
    o.hardware.custom().set_chipset(Chipset::Ocs);
    for (u32 at = 0x1000; at < 0x1900; at += 2) {
        o.put(at, 0xFFFF);
    }
    o.clock.now = 1000;
    o.hardware.write(0xDFF054, 4, 0x1000);
    o.hardware.write(0xDFF040, 2, 0x0100);
    o.hardware.write(0xDFF042, 2, 0);
    o.hardware.write(0xDFF066, 2, 0);
    o.hardware.write(0xDFF05C, 4, (1100u << 16) | 1);
    CHECK_EQ(o.get(0x1000), 0xFFFFu);
    CHECK(!blitter_busy(o, 1000));
}

// The largest blit BLTSIZE asks for, 64 by 1024 words, still ends with its
// write: D alone, 131072 colour clocks, 36954.0 us on PAL.
void the_largest_bltsize_blit_ends_with_its_write() {
    Rig r;
    r.memory.assign(0x40000, 0xFF);
    r.hardware.set_chip_memory(r.memory.data(), static_cast<u32>(r.memory.size()));
    r.clock.now = 1000;
    start_cpu_blit(r, 0x0100, 0, 0);
    CHECK(!r.hardware.custom().blitter_busy());
    CHECK_EQ(r.get(0x1000), 0u);
    CHECK_EQ(r.get(0x20FFE), 0u);
    CHECK_EQ(r.get(0x21000), 0xFFFFu);
    CHECK(blitter_busy(r, 1000 + 36954));
    CHECK(!blitter_busy(r, 1000 + 36955));
}

// A processor's big blit past the largest BLTSIZE one runs the rest of its
// rows in run_blit, as the copper's does: 33 rows of 2048 words, D alone,
// leave the last row to it. BBUSY and BLIT still come as the chips end it,
// 135168 colour clocks, 38108.8 us on PAL, and not before its rows are
// done; a wait for either halts until the change that ends them.
void a_big_cpu_blit_runs_its_last_rows_on() {
    Rig r;
    r.memory.assign(0x40000, 0xFF);
    r.hardware.set_chip_memory(r.memory.data(), static_cast<u32>(r.memory.size()));
    u32 changes = 0;
    r.hardware.set_change_hook([](void* ctx) { ++*static_cast<u32*>(ctx); }, &changes);
    CustomChips& chips = r.hardware.custom();
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                                      CustomChips::kBlitterInterrupt));
    const auto start = [&r](u64 at) {
        r.clock.now = at;
        r.hardware.write(0xDFF054, 4, 0x10000);
        r.hardware.write(0xDFF040, 2, 0x0100);
        r.hardware.write(0xDFF042, 2, 0);
        r.hardware.write(0xDFF066, 2, 0);
        r.hardware.write(0xDFF05C, 2, 33);
        r.hardware.write(0xDFF05E, 2, 0);
    };
    const auto blit_clear = [](u32 v) { return (v & CustomChips::kBlitterInterrupt) == 0; };
    const auto busy = [](u32 v) { return (v & CustomChips::kBlitterBusy) != 0; };

    // The rows are done before the chips' time is up.
    start(1000);
    CHECK(chips.blitter_busy());
    CHECK_EQ(r.get(0x2FFFE), 0u);
    CHECK_EQ(r.get(0x30000), 0xFFFFu);
    CHECK_EQ(chips.blit_end_us(), 39109ull);
    CHECK_EQ(r.hardware.next_timed_request_us(r.timing.at(1000)), ~0ull);
    r.clock.now = 2000;
    const u32 before = changes;
    u32 budget = 4096;
    CHECK(!chips.run_blit(budget));
    CHECK_EQ(budget, 2048u);
    CHECK_EQ(changes, before + 1);
    CHECK_EQ(r.get(0x30FFE), 0u);
    CHECK_EQ(r.get(0x31000), 0xFFFFu);
    CHECK_EQ(chips.intreq() & CustomChips::kBlitterInterrupt, 0);
    CHECK_EQ(r.hardware.next_timed_request_us(r.timing.at(2000)), 39109ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF01E, 2, blit_clear), 39109ull);
    CHECK(blitter_busy(r, 39108));
    CHECK(!blitter_busy(r, 39109));
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & CustomChips::kBlitterInterrupt,
             static_cast<u32>(CustomChips::kBlitterInterrupt));
    CHECK((r.hardware.read(0xDFF002, 2) & CustomChips::kBlitterZero) != 0);

    // Rows are still left when the chips' time ends.
    r.hardware.write(0xDFF09C, 2, CustomChips::kBlitterInterrupt);
    start(50000);
    r.clock.now = 88109;
    const VideoNow late = r.timing.at(88109);
    CHECK_EQ(r.hardware.interrupt_requests(late), 0);
    CHECK_EQ(r.hardware.next_timed_request_us(late), ~0ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF002, 2, busy), ~0ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF01E, 2, blit_clear), ~0ull);
    CHECK(blitter_busy(r, 88109));
    budget = 4096;
    CHECK(!chips.run_blit(budget));
    CHECK(!blitter_busy(r, 88109));
    CHECK_EQ(r.hardware.interrupt_requests(r.timing.at(88109)),
             CustomChips::kBlitterInterrupt);
}

// A program's interrupts given back: INTENA as it was before, CIA-B with
// its timers stopped and no source enabled or pending.
void interrupts_given_back_leave_nothing_requested() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xDFF09A, 2, 0xC020);  // the system's INTEN and VERTB
    r.hardware.write(0xDFF09A, 2, 0xA000);  // a program's EXTER
    r.hardware.write(0xBFDD00, 1, 0x83);    // CIA-B ICR: timers A and B
    r.hardware.write(0xBFD400, 1, 0x03);    // TALO
    r.hardware.write(0xBFD500, 1, 0x00);    // TAHI
    r.hardware.write(0xBFDE00, 1, 0x01);    // CRA START, continuous
    r.hardware.write(0xBFD600, 1, 0x40);    // TBLO
    r.hardware.write(0xBFD700, 1, 0x00);    // TBHI
    r.hardware.write(0xBFDF00, 1, 0x11);    // CRB START with the load strobe
    r.clock.now = kSecond + kTenMicroseconds;
    CHECK(r.hardware.cia_b().requesting(r.timing.at(r.clock.now).eclocks));

    r.hardware.give_back_interrupts(0x4020);
    CHECK_EQ(r.hardware.read(0xDFF01C, 2), 0x4020u);
    CHECK_EQ(r.hardware.read(0xBFDE00, 1) & 0x01u, 0u);
    CHECK_EQ(r.hardware.read(0xBFDF00, 1) & 0x01u, 0u);
    r.clock.now = kSecond * 2;
    CHECK(!r.hardware.cia_b().requesting(r.timing.at(r.clock.now).eclocks));
    CHECK_EQ(r.hardware.read(0xBFDD00, 1), 0u);
    CHECK_EQ(r.hardware.read(0xDFF01E, 2) & 0x2000u, 0u);
}

// Level 3 is requested once a frame while INTEN and VERTB are enabled: a
// handler that clears VERTB ends the request until the next frame, and
// one that does not is still entered only once a frame.
void the_vertical_blank_interrupt_comes_once_a_frame() {
    Rig r;
    CustomChips& custom = r.hardware.custom();
    r.clock.now = 2 * kFrameUs + kLineUs;
    CHECK(!custom.vertical_blank_requested(2));
    r.hardware.write(0xDFF09A, 2, 0x8020);  // VERTB without INTEN
    CHECK(custom.vertical_blank_pending(2));
    CHECK(!custom.vertical_blank_requested(2));
    r.hardware.write(0xDFF09A, 2, 0xC000);
    CHECK(custom.vertical_blank_requested(2));

    // The handler clears it in frame 2: nothing until frame 3.
    custom.take_vertical_blank(2);
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    CHECK(!custom.vertical_blank_requested(2));
    CHECK(custom.vertical_blank_requested(3));

    // A handler that leaves it set is entered again only in frame 4.
    custom.take_vertical_blank(3);
    CHECK(!custom.vertical_blank_requested(3));
    CHECK(custom.vertical_blank_requested(4));

    // Set by software it stays requested until cleared.
    custom.take_vertical_blank(4);
    r.hardware.write(0xDFF09C, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kVerticalBlank));
    CHECK(custom.vertical_blank_requested(4));
    r.clock.now = 4 * kFrameUs + kLineUs;
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    CHECK(!custom.vertical_blank_requested(4));

    // INTENA cleared, or given back without VERTB, holds it off.
    r.hardware.write(0xDFF09A, 2, CustomChips::kVerticalBlank);
    CHECK(!custom.vertical_blank_requested(5));
    r.hardware.write(0xDFF09A, 2, 0xC020);
    r.hardware.give_back_interrupts(0x4000);
    CHECK(!custom.vertical_blank_requested(5));
}

// The requests an interrupt takes: INTREQ's own bits and the vertical blank
// a frame synthesises, each only with its INTENA bit and the master bit.
void interrupt_requests_follow_intena_intreq_and_frames() {
    Rig r;
    r.clock.now = 2 * kFrameUs + kLineUs;
    const VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);

    r.hardware.write(0xDFF09A, 2, 0x8020);  // VERTB without INTEN
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);
    r.hardware.write(0xDFF09A, 2, 0xC000);  // and the master bit
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kVerticalBlank);

    r.hardware.custom().take_vertical_blank(now.frames);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);
    r.hardware.write(0xDFF09C, 2, 0x8020);  // set VERTB by software
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kVerticalBlank);
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);

    // DSKBLK asks only once its INTENA bit is set, and the master bit holds
    // every request off.
    r.hardware.write(0xDFF09C, 2, 0x8002);  // set DSKBLK
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);
    r.hardware.write(0xDFF09A, 2, 0x8002);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kDiskBlockInterrupt);
    r.hardware.write(0xDFF09A, 2, 0x4000);  // clear the master bit
    CHECK_EQ(r.hardware.interrupt_requests(now), 0u);
}

// The CIAs' lines ask as PORTS and EXTER while INTENA enables them.
void interrupt_requests_show_the_cias_lines() {
    Rig r;
    r.hardware.write(0xDFF09A, 2, 0xC008);  // INTEN and PORTS
    r.hardware.write(0xBFED01, 1, Cia::kSetClear | Cia::kIcrSerial);
    r.hardware.set_chip_input(true);
    r.hardware.keyboard_key(0x65);
    VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kPortsInterrupt);

    // CIA-B's timer asks as EXTER instead.
    r.hardware.write(0xDFF09A, 2, CustomChips::kPortsInterrupt);  // clear PORTS
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear |
                                      CustomChips::kExternalInterrupt));
    r.clock.now = kSecond;
    r.hardware.write(0xBFDD00, 1, Cia::kSetClear | Cia::kIcrTimerA);
    r.hardware.write(0xBFD400, 1, 0x03);     // TALO
    r.hardware.write(0xBFD500, 1, 0x00);     // TAHI
    r.hardware.write(0xBFDE00, 1, 0x11);     // CRA: load and start
    r.clock.now = kSecond + kTenMicroseconds;
    now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), CustomChips::kExternalInterrupt);
}

// When the first interrupt the program enabled can come due by time alone:
// at once while one is due, at the next frame for VERTB, at a CIA timer's
// underflow, and never without the master bit.
void timed_requests_come_with_frames_and_cia_timers() {
    Rig r;
    r.clock.now = 2 * kFrameUs + kLineUs;
    VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.next_timed_request_us(now), ~0ull);
    r.hardware.write(0xDFF09A, 2, 0xC020);  // INTEN and VERTB
    CHECK_EQ(r.hardware.next_timed_request_us(now), 0ull);
    r.hardware.custom().take_vertical_blank(now.frames);
    const u64 frame = r.timing.next_frame_us(now.now_us);
    CHECK_EQ(frame, 3 * kFrameUs);
    CHECK_EQ(r.hardware.next_timed_request_us(now), frame);

    // CIA-B's timer A, 100 E clocks from now, as EXTER.
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kExternalInterrupt));
    r.hardware.write(0xBFDD00, 1, Cia::kSetClear | Cia::kIcrTimerA);
    r.hardware.write(0xBFD400, 1, 100);   // TALO
    r.hardware.write(0xBFD500, 1, 0x00);  // TAHI
    r.hardware.write(0xBFDE00, 1, 0x11);  // CRA: load and start
    now = r.timing.at(r.clock.now);
    const u64 timer = r.hardware.next_timed_request_us(now);
    CHECK(timer > now.now_us && timer < now.now_us + 200);

    // A timer whose line INTENA holds off does not count.
    r.hardware.write(0xDFF09A, 2, CustomChips::kExternalInterrupt);
    CHECK_EQ(r.hardware.next_timed_request_us(now), frame);
    r.hardware.write(0xDFF09A, 2, 0x4000);  // clear the master bit
    CHECK_EQ(r.hardware.next_timed_request_us(now), ~0ull);
}

// A pending request the program's mask holds off keeps no wait from
// halting; one above the mask does.
void a_masked_request_is_not_due() {
    Rig r;
    r.clock.now = 2 * kFrameUs + kLineUs;
    const VideoNow now = r.timing.at(r.clock.now);
    r.hardware.write(0xDFF09A, 2, 0xC020);  // INTEN and VERTB, level 3
    const u64 frame = r.timing.next_frame_us(now.now_us);
    CHECK_EQ(r.hardware.next_timed_request_us(now, nullptr, 0, 2), 0ull);
    CHECK_EQ(r.hardware.next_timed_request_us(now, nullptr, 0, 3), frame);
    CHECK_EQ(r.hardware.next_timed_request_us(now, nullptr, 0, 7), frame);
}

// A loop that writes INTENA each turn may halt only if a turn leaves INTENA
// as it is and enables nothing on the way that it does not already.
void a_halt_takes_the_place_of_turns_that_leave_intena_be() {
    Rig r;
    r.clock.now = 2 * kFrameUs + kLineUs;
    const VideoNow now = r.timing.at(r.clock.now);
    const auto next = [&](u16 intena, std::initializer_list<u16> writes) {
        r.hardware.write(0xDFF09A, 2, CustomChips::kIntMask);  // all off
        r.hardware.write(0xDFF09A, 2, static_cast<u16>(CustomChips::kSetClear | intena));
        r.hardware.custom().take_vertical_blank(now.frames);
        return r.hardware.next_timed_request_us(now, writes.begin(),
                                                static_cast<u32>(writes.size()));
    };
    const u64 frame = r.timing.next_frame_us(now.now_us);
    // DSKBLK held off a while and back on, with it on between turns.
    CHECK_EQ(next(0x4022, {0x0002, 0x8002}), frame);
    // Off between turns: a turn would enable it for a while.
    CHECK_EQ(next(0x4020, {0x8002, 0x0002}), 0ull);
    CHECK_EQ(next(0x4020, {0x0002, 0x8002}), 0ull);
    // Interrupts open for one look only.
    CHECK_EQ(next(0x0020, {0xC000, 0x4000}), 0ull);
    // Closed for a while with them open between turns: the bound is that of
    // the enables as they are.
    CHECK_EQ(next(0x4020, {0x4000, 0xC000}), frame);
    // A turn that ends other than it began.
    CHECK_EQ(next(0x4022, {0x0002}), 0ull);
    CHECK_EQ(next(0x4020, {0xC000, 0x4000}), 0ull);
    // Writes of what is there already, and one that clears nothing.
    CHECK_EQ(next(0x4020, {0xC000, 0x8020, 0x0000}), frame);
    // Master off before and during: nothing comes by time.
    CHECK_EQ(next(0x0022, {0x0002, 0x8002}), ~0ull);
}

// A wait for a button, the joystick or the mouse halts until an input
// changes: none of them changes by time.
void a_wait_for_an_input_halts_until_it_changes() {
    Rig r;
    u32 changes = 0;
    r.hardware.set_change_hook([](void* ctx) { ++*static_cast<u32*>(ctx); }, &changes);

    const auto left_up = [](u32 v) { return (v & 0x40) != 0; };
    CHECK_EQ(r.hardware.steady_while(0xBFE001, 1, left_up), ~0ull);
    r.hardware.set_left_button(true);
    r.hardware.set_left_button(true);
    CHECK_EQ(changes, 1u);
    CHECK_EQ(r.hardware.steady_while(0xBFE001, 1, left_up), 0u);
    // A line the floppy's status drives may change at any time: no halt.
    const auto floppy_bit = [](u32 v) { return (v & 0x20) != 0; };
    CHECK_EQ(r.hardware.steady_while(0xBFE001, 1, floppy_bit), 0u);

    CHECK_EQ(r.hardware.steady_while(0xDFF00C, 2, [](u32 v) { return (v & 2) == 0; }), ~0ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF00A, 2, [](u32 v) { return v == 0; }), 0u);

    r.hardware.set_chip_input(true);
    const auto right_free = [](u32 v) { return (v & 0x0002) == 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF00C, 2, right_free), ~0ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF00C, 1, right_free), ~0ull);
    CHECK_EQ(r.hardware.steady_while(0xDFF00D, 1, right_free), ~0ull);
    r.hardware.set_joystick(false, false, false, true);
    CHECK_EQ(r.hardware.steady_while(0xDFF00C, 2, right_free), 0u);
    CHECK_EQ(r.hardware.steady_while(0xDFF00D, 1, right_free), 0u);
    CHECK_EQ(r.hardware.steady_while(0xDFF00C, 1, right_free), ~0ull);

    const auto right_up = [](u32 v) {
        return (v & CustomChips::kPotgorRightButton) != 0;
    };
    CHECK_EQ(r.hardware.steady_while(0xDFF016, 2, right_up), ~0ull);
    r.hardware.set_right_button(true);
    CHECK_EQ(r.hardware.steady_while(0xDFF016, 2, right_up), 0u);

    const auto mouse_still = [](u32 v) { return v == 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF00A, 2, mouse_still), ~0ull);
    r.hardware.move_mouse(1, 0);
    CHECK_EQ(r.hardware.steady_while(0xDFF00A, 2, mouse_still), 0u);
}

// A wait for a request halts until the first one that comes due by time.
void a_wait_for_a_request_halts_until_it_comes_due() {
    Rig r;
    r.clock.now = 2 * kFrameUs + kLineUs;
    const VideoNow now = r.timing.at(r.clock.now);
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | AmigaHardware::kKickstartIntena));
    r.hardware.custom().take_vertical_blank(now.frames);
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);

    const auto wait_vertb = [](u32 v) { return (v & 0x20) == 0; };
    const u64 frame = r.timing.next_frame_us(r.clock.now);
    CHECK_EQ(r.hardware.steady_while(0xDFF01F, 1, wait_vertb), frame);

    // The bit already set ends the wait now.
    r.hardware.write(0xDFF09C, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kVerticalBlank));
    CHECK_EQ(r.hardware.steady_while(0xDFF01F, 1, wait_vertb), 0u);

    // A CIA-A timer's PORTS request, due before the next frame.
    r.hardware.write(0xDFF09C, 2, CustomChips::kVerticalBlank);
    r.hardware.write(0xBFED01, 1, static_cast<u32>(Cia::kSetClear | Cia::kIcrTimerA));
    r.hardware.write(0xBFE401, 1, 100);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x11);
    const u64 due = r.hardware.cia_a().request_due();
    CHECK(due != Cia::kNever);
    const u64 expected = r.timing.us_at_eclock(due);
    const auto wait_ports = [](u32 v) { return (v & 0x08) == 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF01F, 1, wait_ports), expected);
}

// A disk read of 0x1980 words, as Toki's boot block starts it, raises
// DSKBLK well inside the loop it counts down first: the counted wait is
// 0x25000 turns of 42 68000 cycles at 7093790 Hz.
void a_disk_read_ends_before_a_counted_wait_runs_out() {
    constexpr u64 kCountedWaitUs = 0x25000ull * 42 * 1000000 / 7093790;
    constexpr u16 kReadWords = 0x1980;
    const std::vector<u8> image(kDiskBytes);
    const auto read_end_us = [&image](bool turbo) {
        Rig r;
        r.hardware.set_floppy_image(0, image.data(), static_cast<u32>(image.size()));
        r.hardware.set_floppy_turbo(turbo);
        change_port_b(r, 0x80, false);  // /MTR low
        change_port_b(r, 0x08, false);  // DF0 selected
        r.hardware.write(0xDFF096, 2,
                         static_cast<u16>(CustomChips::kSetClear | CustomChips::kDmaEnable |
                                          CustomChips::kDiskDma));
        r.hardware.write(0xDFF020, 2, 0);
        r.hardware.write(0xDFF022, 2, 0x1000);
        const u16 read = static_cast<u16>(0x8000 | kReadWords);  // DSKLEN DMAEN, a read
        r.hardware.write(0xDFF024, 2, read);
        r.hardware.write(0xDFF024, 2, read);
        const auto wait_dskblk = [](u32 v) {
            return (v & CustomChips::kDiskBlockInterrupt) == 0;
        };
        return r.hardware.steady_while(0xDFF01F, 1, wait_dskblk);
    };
    const u64 real = read_end_us(false);
    const u64 turbo = read_end_us(true);
    CHECK(real > 0 && real < kCountedWaitUs);
    CHECK(turbo > 0 && turbo < real);
}

// While a handler serves a request it took late, the beam registers read
// as the beam was the lag before, and a wait for a beam position ends when
// the beam read so reaches it, a moment on the clock as ever. A lag longer
// than the clock has run leaves the beam as it is.
void the_beam_read_lags_for_a_late_handler() {
    Rig r;
    r.clock.now = 199 * kLineUs + 32;
    const u32 then = r.hardware.read(0xDFF004, 4);
    r.clock.now = 299 * kLineUs + 32;
    const u32 now = r.hardware.read(0xDFF004, 4);
    CHECK(then != now);
    r.hardware.set_beam_lag_us(100 * kLineUs);
    CHECK_EQ(r.hardware.beam_lag_us(), 100 * kLineUs);
    CHECK_EQ(r.hardware.read(0xDFF004, 4), then);
    CHECK_EQ(r.hardware.read(0xDFF004, 2), then >> 16);
    CHECK_EQ(r.hardware.read(0xDFF006, 2), then & 0xFFFF);
    CHECK_EQ(r.hardware.read(0xDFF007, 1), then & 0xFF);

    const auto before_line_200 = [](u32 v) { return v != 0xC800u; };
    r.clock.now = 299 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF006, 2, before_line_200), r.clock.now + 63u);
    r.clock.now = 300 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF006, 2, before_line_200), 0u);

    r.clock.now = 299 * kLineUs + 32;
    r.hardware.set_beam_lag_us(r.clock.now + 1);
    CHECK_EQ(r.hardware.read(0xDFF004, 4), now);
    r.hardware.set_beam_lag_us(0);
    CHECK_EQ(r.hardware.read(0xDFF004, 4), now);

    // A read held up reads the beam as it was when it was made, the lag
    // put in as ever.
    r.clock.now = 400 * kLineUs;
    CHECK_EQ(r.hardware.read_at(0xDFF004, 4, 299 * kLineUs + 32), now);
    r.hardware.set_beam_lag_us(100 * kLineUs);
    CHECK_EQ(r.hardware.read_at(0xDFF004, 4, 299 * kLineUs + 32), then);
    CHECK_EQ(r.hardware.read_at(0xDFF006, 2, 299 * kLineUs + 32), then & 0xFFFF);
    r.hardware.set_beam_lag_us(0);
}

// A wait for a beam position read as a word or long ends at that position.
void a_wait_for_a_beam_word_halts_until_its_position() {
    Rig r;
    const auto before_line_200 = [](u32 v) { return v != 0xC800u; };
    r.clock.now = 10 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF006, 2, before_line_200),
             r.clock.now + 1151u);
    r.clock.now = 199 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF006, 2, before_line_200),
             r.clock.now + 63u);
    r.clock.now = 200 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF006, 2, before_line_200), 0u);

    const auto before_line_300 = [](u32 v) { return (v & 0x1FF00u) != 0x12C00u; };
    r.clock.now = 290 * kLineUs;
    CHECK_EQ(r.hardware.steady_while(0xDFF004, 4, before_line_300),
             r.clock.now + 639u);
}

// A wait for the blitter halts until its time is over, and does not halt
// once it is.
void a_wait_for_the_blitter_halts_until_it_is_done() {
    Rig r;
    r.clock.now = 1000;
    start_cpu_blit(r, 0x0100, 400, 23);
    const u64 end = r.hardware.custom().blit_end_us();
    CHECK(end > r.clock.now);
    const auto busy = [](u32 v) { return (v & 0x4000) != 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF002, 2, busy), end);
    r.clock.now = end;
    CHECK_EQ(r.hardware.steady_while(0xDFF002, 2, busy), 0u);
}

// ICR can be looked at without taking what a read clears.
void peeking_at_icr_leaves_it_for_the_read() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 0x01);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x01);
    r.hardware.write(0xBFED01, 1, 0x81);
    r.clock.now = kSecond + kTenMicroseconds;
    const u64 eclocks = r.timing.at(r.clock.now).eclocks;
    const u8 first = r.hardware.cia_a().peek_icr(eclocks);
    CHECK_EQ(first & 0x81u, 0x81u);
    CHECK_EQ(r.hardware.cia_a().peek_icr(eclocks), first);
    CHECK_EQ(r.hardware.read(0xBFED01, 1), first);
    CHECK_EQ(r.hardware.read(0xBFED01, 1), 0u);
}

// A wait for a CIA source halts until the source's timer comes due.
void a_wait_for_a_cia_source_halts_until_it_comes_due() {
    Rig r;
    r.clock.now = kSecond;
    r.hardware.write(0xBFE401, 1, 100);
    r.hardware.write(0xBFE501, 1, 0x00);
    r.hardware.write(0xBFEE01, 1, 0x11);
    const u64 due = r.hardware.cia_a().underflow_due(Cia::kIcrTimerA);
    CHECK(due != Cia::kNever);
    const u64 expected = r.timing.us_at_eclock(due);
    const auto timer_a_clear = [](u32 v) { return (v & Cia::kIcrTimerA) == 0; };
    CHECK_EQ(r.hardware.steady_while(0xBFED01, 1, timer_a_clear), expected);
}

// A change of an input, a request, an enable, a blit or a CIA register
// tells the hook; a level or value that is already there does not.
void a_change_of_the_hardware_reaches_the_hook() {
    Rig r;
    u32 changes = 0;
    r.hardware.set_change_hook([](void* ctx) { ++*static_cast<u32*>(ctx); }, &changes);

    r.hardware.set_left_button(true);
    r.hardware.set_left_button(true);
    r.hardware.set_left_button(false);
    r.hardware.set_right_button(true);
    r.hardware.set_right_button(true);
    r.hardware.set_chip_input(true);
    r.hardware.set_joystick(false, false, false, true);
    r.hardware.set_joystick(false, false, false, true);
    r.hardware.set_joystick_fire(true);
    r.hardware.set_joystick_fire(true);
    r.hardware.move_mouse(0, 0);
    r.hardware.move_mouse(2, 0);
    r.hardware.keyboard_key(0x65);
    CHECK_EQ(changes, 7u);

    r.hardware.write(0xDFF09A, 2, CustomChips::kSetClear | 0x0020);
    r.hardware.write(0xDFF09C, 2, 0x0020);
    r.hardware.write(0xDFF096, 2, CustomChips::kSetClear | 0x0200);
    r.hardware.custom().write_word(CustomChips::INTREQ, 0x0002);
    r.hardware.write(0xDFF058, 2, 0x0042);
    r.hardware.write(0xBFE401, 1, 0x10);
    r.hardware.set_floppy_image(0, nullptr, 0);
    CHECK_EQ(changes, 14u);

    // A blit the copper started tells the hook when it ends.
    r.hardware.custom().write_word(CustomChips::BLTCON0, 0x09F0);
    r.hardware.custom().write_word(CustomChips::BLTCON1, 0);
    r.hardware.custom().start_blit(bltsize_of(0x0042));
    u32 budget = 0x100;
    CHECK(!r.hardware.custom().run_blit(budget));
    CHECK_EQ(changes, 15u);
}

// Each autovector level asks for its INTREQ bits, and the highest request
// above the SR mask is the one an interrupt takes.
void interrupt_levels_take_the_highest_above_the_mask() {
    CHECK_EQ(CustomChips::level_requests(1), 0x0007u);
    CHECK_EQ(CustomChips::level_requests(2), 0x0008u);
    CHECK_EQ(CustomChips::level_requests(3), 0x0070u);
    CHECK_EQ(CustomChips::level_requests(4), 0x0780u);
    CHECK_EQ(CustomChips::level_requests(5), 0x1800u);
    CHECK_EQ(CustomChips::level_requests(6), 0x2000u);
    CHECK_EQ(CustomChips::level_requests(7), 0u);

    const u16 ports_and_vertb = CustomChips::kPortsInterrupt | CustomChips::kVerticalBlank;
    const u16 all = ports_and_vertb | CustomChips::kExternalInterrupt;
    CHECK_EQ(CustomChips::highest_interrupt_level(ports_and_vertb, 0), 3u);
    CHECK_EQ(CustomChips::highest_interrupt_level(ports_and_vertb, 3), 0u);
    CHECK_EQ(CustomChips::highest_interrupt_level(all, 3), 6u);
    CHECK_EQ(CustomChips::highest_interrupt_level(CustomChips::kPortsInterrupt, 2), 0u);
}

// A Kickstart machine has its interrupts on at power-on, the master bit and
// VERTB among them, so that a program that reads INTENAR keeps them.
void a_kickstart_machine_runs_with_its_interrupts_on() {
    Rig r;
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | AmigaHardware::kKickstartIntena));
    CHECK_EQ(r.hardware.read(0xDFF01C, 2), AmigaHardware::kKickstartIntena);
    CHECK(r.hardware.custom().vertical_blank_requested(1));
}

// A Kickstart machine leaves CIA-B port B driven and every line high, so
// that a disk loader's first step of the head is a falling edge.
void a_kickstart_machine_leaves_the_floppy_lines_high() {
    Rig r;
    std::vector<u8> image(kDiskBytes);
    r.hardware.custom().floppies().set_image(0, image.data(), static_cast<u32>(image.size()));
    CHECK_EQ(r.hardware.read(0xBFD100, 1), 0xFFu);
    CHECK_EQ(r.hardware.read(0xBFD300, 1), 0xFFu);  // DDRB

    change_port_b(r, 0x80, false);  // /MTR low
    change_port_b(r, 0x08, true);   // /SEL0 high
    change_port_b(r, 0x08, false);  // DF0 selected while the motor turns
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x10u, 0u);  // /TK0 low

    change_port_b(r, 0x02, false);  // /DIR inwards
    change_port_b(r, 0x01, false);  // /STEP falls and the head steps
    change_port_b(r, 0x01, true);
    CHECK_EQ(r.hardware.read(0xBFE001, 1) & 0x10u, 0x10u);  // /TK0 high
}

u64 ns_of(u64 clocks) {
    return clocks * 1'000'000'000 / timing_of(g_video_timing.standard()).colour_clock_hz;
}

u64 us_up(u64 ns) { return (ns + 999) / 1000; }

// A block's request comes by time: it is what the next interrupt waits
// for, it ends a wait on INTREQR, and only a read or its delivery raises
// it, so an acknowledge that comes before either leaves it.
void an_audio_block_requests_aud_as_it_starts() {
    Rig r;
    r.clock.now = 20000;
    r.hardware.write(0xDFF09A, 2,
                     static_cast<u16>(CustomChips::kSetClear | CustomChips::kMasterEnable |
                                      0x0080));
    r.hardware.write(0xDFF0A0, 4, 0x00001000);
    r.hardware.write(0xDFF0A4, 2, 100);
    r.hardware.write(0xDFF0A6, 2, 124);
    r.hardware.write(0xDFF096, 2, 0x8201);
    const u64 first = us_up(20'000'000 + ns_of(227));
    VideoNow now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0);
    CHECK_EQ(r.hardware.next_timed_request_us(now), first);
    CHECK_EQ(r.hardware.lines_due_us(now, CustomChips::kAudioInterrupts), first);
    const auto aud0_clear = [](u32 v) { return (v & 0x0080) == 0; };
    CHECK_EQ(r.hardware.steady_while(0xDFF01E, 2, aud0_clear), first);
    r.clock.now = first;
    now = r.timing.at(r.clock.now);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0x0080);
    r.hardware.write(0xDFF09C, 2, 0x0080);  // before any read
    CHECK_EQ(r.hardware.interrupt_requests(now), 0x0080);
    CHECK((r.hardware.read(0xDFF01E, 2) & 0x0080) != 0);
    r.hardware.write(0xDFF09C, 2, 0x0080);
    CHECK_EQ(r.hardware.interrupt_requests(now), 0);
    CHECK_EQ(r.hardware.next_timed_request_us(now), us_up(20'000'000 + ns_of(200 * 124)));
    r.hardware.write(0xDFF09A, 2, 0x0080);  // AUD0 disabled
    CHECK_EQ(r.hardware.next_timed_request_us(now), ~0ull);
    CHECK_EQ(r.hardware.lines_due_us(now, CustomChips::kAudioInterrupts), ~0ull);
}

}  // namespace

int main() {
    copper_and_display_registers_keep_what_was_written();
    the_left_button_shows_on_cia_a_port_a();
    the_right_button_shows_in_potgor();
    the_joystick_shows_in_joy1dat();
    the_keyboard_and_link_sticks_share_port_2();
    a_plugged_port_1_link_stick_shows_on_joy0dat();
    the_port_1_link_stick_shares_the_mouse_buttons();
    a_link_stick_in_port_1_needs_the_chip_input();
    a_read_of_joy1dat_reads_the_joystick();
    the_mouse_steps_joy0dat();
    the_keyboard_and_fire_reach_cia_a();
    the_cia_lines_say_when_they_ask();
    vertical_blank_request_follows_the_frames();
    display_registers_store_with_their_masks();
    beam_reads_follow_the_clock();
    the_chips_start_with_the_timings_standard();
    vposr_holds_id_long_frame_and_v8();
    the_chip_reads_follow_the_chip_set();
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
    cia_timer_a_counts_e_clocks();
    cia_timer_load_strobe_reloads_the_latch();
    cia_timer_underflow_reaches_icr();
    cia_icr_shows_a_source_that_is_not_enabled();
    cia_timer_one_shot_stops_at_underflow();
    cia_timer_b_counts_e_clocks();
    a_cia_reports_its_request_without_clearing_it();
    intreqr_shows_the_cias_requests();
    the_blitter_runs_from_cpu_writes();
    a_cpu_blit_keeps_bbusy_for_its_cycles();
    a_cpu_blit_requests_blit_as_it_ends();
    a_cpu_line_keeps_bbusy_for_its_pixels();
    a_big_blit_keeps_bbusy_for_its_cycles();
    the_largest_bltsize_blit_ends_with_its_write();
    a_big_cpu_blit_runs_its_last_rows_on();
    interrupts_given_back_leave_nothing_requested();
    the_vertical_blank_interrupt_comes_once_a_frame();
    interrupt_requests_follow_intena_intreq_and_frames();
    interrupt_requests_show_the_cias_lines();
    timed_requests_come_with_frames_and_cia_timers();
    a_masked_request_is_not_due();
    a_halt_takes_the_place_of_turns_that_leave_intena_be();
    a_wait_for_an_input_halts_until_it_changes();
    a_wait_for_a_request_halts_until_it_comes_due();
    a_disk_read_ends_before_a_counted_wait_runs_out();
    a_wait_for_a_beam_word_halts_until_its_position();
    the_beam_read_lags_for_a_late_handler();
    a_wait_for_the_blitter_halts_until_it_is_done();
    peeking_at_icr_leaves_it_for_the_read();
    a_wait_for_a_cia_source_halts_until_it_comes_due();
    a_change_of_the_hardware_reaches_the_hook();
    interrupt_levels_take_the_highest_above_the_mask();
    a_kickstart_machine_runs_with_its_interrupts_on();
    a_kickstart_machine_leaves_the_floppy_lines_high();
    an_audio_block_requests_aud_as_it_starts();
    return check::finish("test_amiga_hardware");
}
