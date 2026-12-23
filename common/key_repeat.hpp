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

#include "hid_rawkey.hpp"
#include "types.hpp"

namespace hombre {

// Repeats the key held down, as input.device does: the key pressed last,
// once it has been down for the threshold and then once every period. A key
// pressed after it takes over, and its release ends it. The modifiers and
// Caps Lock do not repeat, and changing them leaves the key repeating.
class KeyRepeat {
public:
    static constexpr usize kReportBytes = 8;
    static constexpr usize kKeySlots = 6;
    // The shortest period kept, whatever a program asks for.
    static constexpr u64 kShortestPeriodUs = 10000;

    // Takes a HID boot keyboard report read at now_us. The rollover error
    // report, in which every slot is 0x01, is ignored.
    void feed(const u8 report[kReportBytes], u64 now_us) {
        const u8* slots = report + 2;
        if (slots[0] == 1) {
            return;
        }
        modifiers_ = report[0];
        if (usage_ != 0 && !contains(slots, usage_)) {
            usage_ = 0;
        }
        for (usize i = 0; i < kKeySlots; ++i) {
            const u8 usage = slots[i];
            if (usage != 0 && usage != kUsageCapsLock && !contains(held_, usage)) {
                usage_ = usage;
                last_us_ = now_us;
                repeating_ = false;
            }
        }
        for (usize i = 0; i < kKeySlots; ++i) {
            held_[i] = slots[i];
        }
    }

    // The key repeats no more until one is pressed again.
    void stop() { usage_ = 0; }

    // The usage of the key to repeat at now_us, 0 for none. Asked late it
    // gives one repeat, not those missed.
    u8 due(u64 now_us, u64 threshold_us, u64 period_us) {
        if (usage_ == 0) {
            return 0;
        }
        const u64 period = period_us > kShortestPeriodUs ? period_us : kShortestPeriodUs;
        if (now_us - last_us_ < (repeating_ ? period : threshold_us)) {
            return 0;
        }
        last_us_ = now_us;
        repeating_ = true;
        return usage_;
    }

    // The modifier byte of the last report.
    u8 modifiers() const { return modifiers_; }

private:
    static bool contains(const u8* slots, u8 usage) {
        for (usize i = 0; i < kKeySlots; ++i) {
            if (slots[i] == usage) {
                return true;
            }
        }
        return false;
    }

    u64 last_us_ = 0;
    u8 usage_ = 0;
    bool repeating_ = false;
    u8 modifiers_ = 0;
    u8 held_[kKeySlots] = {};
};

}
