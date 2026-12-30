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

#include "hardware/chip_keyboard.hpp"
#include "check.hpp"
#include "stick_bits.hpp"

using namespace hombre;

namespace {

constexpr u8 kUsageP = 0x13;
constexpr u8 kUsageSpace = 0x2C;
constexpr u8 kUsageUp = 0x52;
constexpr u8 kAmigaP = 0x19;
constexpr u8 kAmigaSpace = 0x40;
constexpr u8 kAmigaUp = 0x4C;
constexpr u8 kAmigaCtrl = 0x63;
constexpr u32 kNoByte = 0x100;
constexpr u32 kCiaAPra = 0xBFE001;
constexpr u32 kCiaASdr = 0xBFEC01;
constexpr u32 kCiaAIcr = 0xBFED01;
constexpr u32 kCiaACra = 0xBFEE01;
constexpr u32 kJoy1Dat = 0xDFF00C;
constexpr u32 kFireLine = 0x80;
constexpr u32 kJoystickUp = 0x0100;

u64 frozen_clock(void*) { return 0; }

struct Rig {
    VideoTiming timing{};
    AmigaHardware hardware{};
    ChipKeyboard keyboard{};
    std::vector<u8> memory = std::vector<u8>(0x10000);

    Rig() {
        timing.init(frozen_clock, nullptr, VideoStandard::Pal);
        hardware.init(timing, frozen_clock, nullptr);
        hardware.set_chip_memory(memory.data(), static_cast<u32>(memory.size()));
        hardware.set_chip_input(true);
    }

    void press(u8 modifiers, u8 usage) {
        const u8 report[ChipKeyboard::kReportBytes] = {modifiers, 0, usage, 0, 0, 0, 0, 0};
        u8 keys[ChipKeyboard::kReportBytes];
        keyboard.feed(report, hardware, keys);
    }

    // The raw key code of the next byte the keyboard sends, as a handler
    // takes it: SDR read, then the handshake on CRA's serial port mode,
    // which lets the next byte in. kNoByte when none waits.
    u32 next_code() {
        if ((hardware.read(kCiaAIcr, 1) & Cia::kIcrSerial) == 0) {
            return kNoByte;
        }
        const u8 serial = static_cast<u8>(~hardware.read(kCiaASdr, 1));
        hardware.write(kCiaACra, 1, Cia::kCrSpMode);
        hardware.write(kCiaACra, 1, 0);
        return static_cast<u8>(serial >> 1 | serial << 7);
    }

    bool fire() { return (hardware.read(kCiaAPra, 1) & kFireLine) == 0; }
};

// A key that is no part of the joystick goes down and up through the serial
// port alone.
void a_key_goes_through_the_serial_port() {
    Rig r;
    r.press(0, kUsageP);
    CHECK_EQ(r.next_code(), u32{kAmigaP});
    CHECK(!r.fire());
    r.press(0, 0);
    CHECK_EQ(r.next_code(), u32{kAmigaP | kAmigaKeyUp});
    CHECK_EQ(r.next_code(), kNoByte);
}

// Space and Right Ctrl fire, and the cursor keys move the stick, for as
// long as a report holds them.
void the_joystick_keys_hold_the_joystick() {
    Rig r;
    r.press(0, kUsageSpace);
    CHECK(r.fire());
    r.press(0, 0);
    CHECK(!r.fire());
    r.press(kModRCtrl, 0);
    CHECK(r.fire());
    r.press(0, 0);
    CHECK(!r.fire());
    r.press(0, kUsageUp);
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2) & kJoystickUp, kJoystickUp);
    r.press(0, 0);
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2), 0u);
}

// A program that never reads the joystick has its keys as keys as well.
void a_program_without_the_joystick_has_its_keys() {
    Rig r;
    r.press(0, kUsageSpace);
    r.press(0, 0);
    r.press(kModRCtrl, 0);
    r.press(0, 0);
    r.press(0, kUsageUp);
    r.press(0, 0);
    const u32 codes[] = {kAmigaSpace, kAmigaSpace | kAmigaKeyUp, kAmigaCtrl,
                         kAmigaCtrl | kAmigaKeyUp, kAmigaUp, kAmigaUp | kAmigaKeyUp};
    for (const u32 code : codes) {
        CHECK_EQ(r.next_code(), code);
    }
    CHECK_EQ(r.next_code(), kNoByte);
}

// One that reads the joystick has those keys as the joystick alone, as an
// Amiga's joystick sends no key codes: Speedball 2 pauses on any key, and
// stopped at every move and press of fire. Left Ctrl and the other keys
// still come.
void a_program_that_reads_the_joystick_has_its_keys_as_the_joystick() {
    Rig r;
    r.hardware.read(kJoy1Dat, 2);
    r.press(0, kUsageSpace);
    CHECK(r.fire());
    r.press(kModRCtrl, kUsageUp);
    CHECK(r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2) & kJoystickUp, kJoystickUp);
    r.press(0, 0);
    CHECK(!r.fire());
    CHECK_EQ(r.next_code(), kNoByte);
    r.press(kModLCtrl, kUsageP);
    CHECK_EQ(r.next_code(), u32{kAmigaCtrl});
    CHECK_EQ(r.next_code(), u32{kAmigaP});
}

// A key that went down as a key before the program read the joystick goes
// up with the next report, and its keys come again once the program gives
// the chips back.
void a_joystick_key_already_down_goes_up() {
    Rig r;
    r.press(0, kUsageSpace);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace});
    r.hardware.read(kJoy1Dat, 2);
    r.press(0, kUsageSpace);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace | kAmigaKeyUp});
    CHECK(r.fire());
    r.hardware.set_chip_input(false);
    r.hardware.set_chip_input(true);
    r.press(0, kUsageSpace);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace});
}

// The program's keyboard gets the report without the joystick's keys, the
// system's too.
void the_keys_left_are_the_programs() {
    Rig r;
    const u8 report[ChipKeyboard::kReportBytes] = {kModRCtrl | kModLShift, 0, kUsageSpace,
                                                   kUsageP, kUsageUp, 0, 0, 0};
    u8 keys[ChipKeyboard::kReportBytes];
    r.keyboard.feed(report, r.hardware, keys);
    for (usize i = 0; i < sizeof keys; ++i) {
        CHECK_EQ(keys[i], report[i]);
    }
    r.hardware.read(kJoy1Dat, 2);
    r.keyboard.feed(report, r.hardware, keys);
    const u8 without[ChipKeyboard::kReportBytes] = {kModLShift, 0, 0, kUsageP, 0, 0, 0, 0};
    for (usize i = 0; i < sizeof keys; ++i) {
        CHECK_EQ(keys[i], without[i]);
    }
}

// With joystick emulation off, Space, Right Ctrl and the cursor keys stay
// keys even after a program reads JOY1DAT, and the stick and fire stay idle.
void joystick_off_keeps_the_keys_as_keys() {
    Rig r;
    r.keyboard.set_joystick_enabled(false);
    r.hardware.read(kJoy1Dat, 2);
    r.press(0, kUsageSpace);
    CHECK(!r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2), 0u);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace});
    r.press(0, 0);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace | kAmigaKeyUp});
    r.press(kModRCtrl, 0);
    CHECK(!r.fire());
    CHECK_EQ(r.next_code(), u32{kAmigaCtrl});
    r.press(0, 0);
    CHECK_EQ(r.next_code(), u32{kAmigaCtrl | kAmigaKeyUp});
    r.press(0, kUsageUp);
    CHECK(!r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2), 0u);
    CHECK_EQ(r.next_code(), u32{kAmigaUp});
    r.press(0, 0);
    CHECK_EQ(r.next_code(), u32{kAmigaUp | kAmigaKeyUp});
    CHECK_EQ(r.next_code(), kNoByte);
}

// The system's keyboard gets the whole report with joystick emulation off.
void joystick_off_leaves_the_system_report_whole() {
    Rig r;
    r.keyboard.set_joystick_enabled(false);
    r.hardware.read(kJoy1Dat, 2);
    const u8 report[ChipKeyboard::kReportBytes] = {kModRCtrl | kModLShift, 0, kUsageSpace,
                                                   kUsageP, kUsageUp, 0, 0, 0};
    u8 keys[ChipKeyboard::kReportBytes];
    r.keyboard.feed(report, r.hardware, keys);
    for (usize i = 0; i < sizeof keys; ++i) {
        CHECK_EQ(keys[i], report[i]);
    }
    CHECK(!r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2), 0u);
}

// Switching the joystick on while Space is held releases the key and hands
// it to the joystick; switching it off releases the joystick and hands the
// held keys back to the keyboard.
void switching_the_joystick_releases_what_it_held() {
    Rig on;
    on.hardware.read(kJoy1Dat, 2);
    on.keyboard.set_joystick_enabled(false);
    on.press(0, kUsageSpace);
    CHECK_EQ(on.next_code(), u32{kAmigaSpace});
    CHECK(!on.fire());
    u8 keys[ChipKeyboard::kReportBytes];
    CHECK(on.keyboard.set_joystick_enabled(true, on.hardware, keys));
    CHECK_EQ(on.next_code(), u32{kAmigaSpace | kAmigaKeyUp});
    CHECK(on.fire());
    for (usize i = 0; i < sizeof keys; ++i) {
        CHECK_EQ(keys[i], 0u);
    }
    on.press(0, 0);
    CHECK(!on.fire());
    CHECK_EQ(on.next_code(), kNoByte);

    Rig off;
    off.hardware.read(kJoy1Dat, 2);
    off.press(kModRCtrl, kUsageUp);
    CHECK(off.fire());
    CHECK_EQ(off.hardware.read(kJoy1Dat, 2) & kJoystickUp, kJoystickUp);
    CHECK(off.keyboard.set_joystick_enabled(false, off.hardware, keys));
    CHECK(!off.fire());
    CHECK_EQ(off.hardware.read(kJoy1Dat, 2), 0u);
    CHECK_EQ(off.next_code(), u32{kAmigaCtrl});
    CHECK_EQ(off.next_code(), u32{kAmigaUp});
    off.press(0, 0);
    CHECK_EQ(off.next_code(), u32{kAmigaUp | kAmigaKeyUp});
    CHECK_EQ(off.next_code(), u32{kAmigaCtrl | kAmigaKeyUp});
    CHECK_EQ(off.next_code(), kNoByte);
}

// The system's keyboard reads the keys as well, so the joystick keys stay
// keys and the caller sets the stick.
void keys_the_system_reads_too_stay_keys() {
    Rig r;
    r.hardware.read(kJoy1Dat, 2);
    const u8 report[ChipKeyboard::kReportBytes] = {0, 0, kUsageSpace, 0, 0, 0, 0, 0};
    u8 keys[ChipKeyboard::kReportBytes];
    r.keyboard.feed(report, r.hardware, keys, true);
    CHECK_EQ(r.next_code(), u32{kAmigaSpace});
    for (usize i = 0; i < sizeof keys; ++i) {
        CHECK_EQ(keys[i], report[i]);
    }
    CHECK(!r.fire());
}

// The keyboard's joystick shares port 2 with a link's stick: switching the
// joystick off releases the keyboard's keys and leaves the link's stick.
void switching_the_joystick_off_leaves_the_links_stick() {
    Rig r;
    r.hardware.set_link_stick(2, kStickRight);
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2),
             static_cast<u32>(CustomChips::stick_word(false, false, false, true)));
    r.press(kModRCtrl, kUsageUp);
    CHECK(r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2),
             static_cast<u32>(CustomChips::stick_word(true, false, false, true)));
    u8 keys[ChipKeyboard::kReportBytes];
    CHECK(r.keyboard.set_joystick_enabled(false, r.hardware, keys));
    CHECK(!r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2),
             static_cast<u32>(CustomChips::stick_word(false, false, false, true)));
}

// The stick a report holds: the cursor keys, and Space or Right Ctrl fire.
void a_report_holds_a_stick() {
    const u8 none[ChipKeyboard::kReportBytes] = {};
    CHECK_EQ(ChipKeyboard::stick_of(none), u8{0});
    const u8 all[ChipKeyboard::kReportBytes] = {0, 0, 0x52, 0x51, 0x50, 0x4F, 0x2C, 0x13};
    CHECK_EQ(ChipKeyboard::stick_of(all),
             static_cast<u8>(kStickUp | kStickDown | kStickLeft | kStickRight | kStickFire));
    const u8 control[ChipKeyboard::kReportBytes] = {kModRCtrl, 0, 0x13, 0, 0, 0, 0, 0};
    CHECK_EQ(ChipKeyboard::stick_of(control), kStickFire);
    // The report of too many keys at once holds none.
    const u8 rollover[ChipKeyboard::kReportBytes] = {0, 0, 1, 1, 1, 1, 1, 1};
    CHECK_EQ(ChipKeyboard::stick_of(rollover), u8{0});
}

// move_stick sets the stick and leaves the keyboard alone.
void the_stick_moves_without_a_key() {
    Rig r;
    r.hardware.set_chip_input(false);
    ChipKeyboard::move_stick(static_cast<u8>(kStickUp | kStickFire), r.hardware);
    CHECK(r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2),
             static_cast<u32>(CustomChips::stick_word(true, false, false, false)));
    CHECK_EQ(r.next_code(), kNoByte);
    ChipKeyboard::move_stick(0, r.hardware);
    CHECK(!r.fire());
    CHECK_EQ(r.hardware.read(kJoy1Dat, 2), 0u);
}

}

int main() {
    a_key_goes_through_the_serial_port();
    the_joystick_keys_hold_the_joystick();
    a_program_without_the_joystick_has_its_keys();
    a_program_that_reads_the_joystick_has_its_keys_as_the_joystick();
    a_joystick_key_already_down_goes_up();
    the_keys_left_are_the_programs();
    joystick_off_keeps_the_keys_as_keys();
    joystick_off_leaves_the_system_report_whole();
    keys_the_system_reads_too_stay_keys();
    switching_the_joystick_releases_what_it_held();
    switching_the_joystick_off_leaves_the_links_stick();
    a_report_holds_a_stick();
    the_stick_moves_without_a_key();
    return check::finish("test_chip_keyboard");
}
