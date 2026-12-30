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

#pragma once

#include "../hid_rawkey.hpp"
#include "../keymap_se.hpp"
#include "../stick_bits.hpp"
#include "../types.hpp"
#include "amiga_hardware.hpp"

namespace hombre {

// The PC keyboard as a program that has the chips finds it: every key that
// changes goes through CIA-A's serial port as the Amiga keyboard sends it,
// and the cursor keys, Space and Right Ctrl are the joystick in port 2,
// held for as long as a HID report holds them. They are keys as well until
// the program reads the joystick, and from then on the joystick alone, as
// an Amiga's joystick sends no key codes: a game that pauses on any key
// would stop at every move and press of fire. With joystick emulation off,
// they are always keys and port 2 stays idle.
class ChipKeyboard {
public:
    static constexpr usize kReportBytes = RawKeyTracker::kReportBytes;

    // Off keeps the joystick keys as keys and port 2 idle; switching re-feeds
    // the last report so no key or fire button stays down.
    void set_joystick_enabled(bool enabled) { joystick_enabled_ = enabled; }

    bool set_joystick_enabled(bool enabled, AmigaHardware& hardware,
                              u8 (&keys)[kReportBytes]) {
        if (joystick_enabled_ == enabled) {
            return false;
        }
        joystick_enabled_ = enabled;
        if (!have_report_) {
            move_stick(0, hardware);
            return false;
        }
        apply(report_, hardware, keys);
        return true;
    }

    // Gives hardware what report holds, and leaves in keys the report as
    // the program's keyboard has it. shared: the system types the keys as
    // well, so all of them stay keys and the caller sets the stick.
    void feed(const u8 (&report)[kReportBytes], AmigaHardware& hardware, u8 (&keys)[kReportBytes],
              bool shared = false) {
        for (usize s = 0; s < kReportBytes; ++s) {
            report_[s] = report[s];
        }
        have_report_ = true;
        shared_ = shared;
        apply(report, hardware, keys);
    }

    bool joystick_enabled() const { return joystick_enabled_; }

    // The joystick a report holds, as stick_bits's kStick bits.
    static u8 stick_of(const u8 (&report)[kReportBytes]) {
        const u8* slots = report + 2;
        const bool fire = (report[0] & kModRCtrl) != 0 || holds(slots, kUsageSpace);
        return static_cast<u8>((holds(slots, kUsageUp) ? kStickUp : 0) |
                               (holds(slots, kUsageDown) ? kStickDown : 0) |
                               (holds(slots, kUsageLeft) ? kStickLeft : 0) |
                               (holds(slots, kUsageRight) ? kStickRight : 0) |
                               (fire ? kStickFire : 0));
    }

    // Holds the switches of stick, and no others, in port 2.
    static void move_stick(u8 stick, AmigaHardware& hardware) {
        hardware.set_joystick((stick & kStickUp) != 0, (stick & kStickDown) != 0,
                              (stick & kStickLeft) != 0, (stick & kStickRight) != 0);
        hardware.set_joystick_fire((stick & kStickFire) != 0);
    }

private:
    static constexpr usize kKeySlots = RawKeyTracker::kKeySlots;
    static constexpr u8 kUsageRight = 0x4F;
    static constexpr u8 kUsageLeft = 0x50;
    static constexpr u8 kUsageDown = 0x51;
    static constexpr u8 kUsageUp = 0x52;
    static constexpr u8 kUsageSpace = 0x2C;

    void apply(const u8 (&report)[kReportBytes], AmigaHardware& hardware,
               u8 (&keys)[kReportBytes]) {
        const bool joystick_alone = joystick_enabled_ && !shared_ && hardware.joystick_read();
        keys[0] = joystick_alone ? static_cast<u8>(report[0] & ~kModRCtrl) : report[0];
        keys[1] = report[1];
        for (usize s = 2; s < kReportBytes; ++s) {
            keys[s] = joystick_alone && is_joystick_key(report[s]) ? 0 : report[s];
        }
        RawKeyEvent events[RawKeyTracker::kMaxEvents];
        const usize count = tracker_.feed(keys, events, RawKeyTracker::kMaxEvents);
        for (usize k = 0; k < count; ++k) {
            hardware.keyboard_key(events[k].code);
        }
        if (!shared_) {
            move_stick(joystick_enabled_ ? stick_of(report) : u8{0}, hardware);
        }
    }

    static bool holds(const u8* slots, u8 usage) {
        for (usize s = 0; s < kKeySlots; ++s) {
            if (slots[s] == usage) {
                return true;
            }
        }
        return false;
    }

    static bool is_joystick_key(u8 usage) {
        return usage == kUsageSpace || (usage >= kUsageRight && usage <= kUsageUp);
    }

    RawKeyTracker tracker_;
    bool joystick_enabled_ = true;
    bool have_report_ = false;
    bool shared_ = false;
    u8 report_[kReportBytes]{};
};

}
