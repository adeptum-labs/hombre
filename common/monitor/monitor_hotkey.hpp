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

#include "../types.hpp"

namespace hombre {

// A key of the boot keyboard that is Hombre's own: no Amiga keyboard has it,
// so it is kept from everything else.
class SystemKey {
public:
    constexpr explicit SystemKey(u8 usage) : usage_(usage) {}

    // Takes the key out of a boot keyboard report; true when it was not held
    // in the report before.
    bool take(u8 (&report)[8]) {
        bool held = false;
        for (u32 i = 2; i < 8; ++i) {
            if (report[i] == usage_) {
                held = true;
                report[i] = 0;
            }
        }
        const bool pressed = held && !held_;
        held_ = held;
        return pressed;
    }

private:
    u8 usage_;
    bool held_ = false;
};

// F12 opens and closes the system monitor.
class MonitorHotkey : public SystemKey {
public:
    static constexpr u8 kUsageF12 = 0x45;

    constexpr MonitorHotkey() : SystemKey(kUsageF12) {}
};

// F11 shows and hides the figures beside the chip set's picture.
inline constexpr u8 kUsageF11 = 0x44;

// Whether a mouse report may reach the Amiga side: never while the monitor
// is open, and after it closes not until a report shows no button held, that
// report included.
class MonitorMouseGate {
public:
    bool passes(bool open, u8 buttons) {
        if (open) {
            blocked_ = true;
            return false;
        }
        if (!blocked_) {
            return true;
        }
        if (buttons == 0) {
            blocked_ = false;
        }
        return false;
    }

private:
    bool blocked_ = false;
};

}
