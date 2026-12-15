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

#include "hardware/amiga_hardware.hpp"
#include "hid_rawkey.hpp"
#include "keymap_se.hpp"
#include "types.hpp"

namespace hombre {

// The PC keyboard as a program that has the chips finds it: every key that
// changes goes through CIA-A's serial port as the Amiga keyboard sends it,
// and the cursor keys, Space and Right Ctrl are the joystick in port 2 as
// well, held for as long as a HID report holds them.
class ChipKeyboard {
public:
    static constexpr usize kReportBytes = RawKeyTracker::kReportBytes;

    void feed(const u8 (&report)[kReportBytes], AmigaHardware& hardware) {
        RawKeyEvent events[RawKeyTracker::kMaxEvents];
        const usize count = tracker_.feed(report, events, RawKeyTracker::kMaxEvents);
        for (usize k = 0; k < count; ++k) {
            hardware.keyboard_key(events[k].code);
        }
        const u8* slots = report + 2;
        hardware.set_joystick(holds(slots, kUsageUp), holds(slots, kUsageDown),
                              holds(slots, kUsageLeft), holds(slots, kUsageRight));
        hardware.set_joystick_fire((report[0] & kModRCtrl) != 0 || holds(slots, kUsageSpace));
    }

private:
    static constexpr usize kKeySlots = RawKeyTracker::kKeySlots;
    static constexpr u8 kUsageRight = 0x4F;
    static constexpr u8 kUsageLeft = 0x50;
    static constexpr u8 kUsageDown = 0x51;
    static constexpr u8 kUsageUp = 0x52;
    static constexpr u8 kUsageSpace = 0x2C;

    static bool holds(const u8* slots, u8 usage) {
        for (usize s = 0; s < kKeySlots; ++s) {
            if (slots[s] == usage) {
                return true;
            }
        }
        return false;
    }

    RawKeyTracker tracker_;
};

}
