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

#include "../../boopsi/boopsi.hpp"
#include "../../input_device/input_device.hpp"
#include "../../native.hpp"
#include "reaction_ndk.hpp"

// What gadget classes read out of the input they are sent.

namespace hombre::reaction {

inline constexpr u32 kRawSpace = 0x40;
inline constexpr u32 kRawTab = 0x42;
inline constexpr u32 kRawEnter = 0x43;
inline constexpr u32 kRawReturn = 0x44;
inline constexpr u32 kRawEscape = 0x45;
inline constexpr u32 kRawPageUp = 0x48;
inline constexpr u32 kRawPageDown = 0x49;
inline constexpr u32 kRawUp = 0x4C;
inline constexpr u32 kRawDown = 0x4D;
inline constexpr u32 kRawRight = 0x4E;
inline constexpr u32 kRawLeft = 0x4F;
inline constexpr u32 kRawHome = 0x70;
inline constexpr u32 kRawEnd = 0x71;
inline constexpr u32 kShiftKeys = 3;
inline constexpr u32 kAltKeys = 0x30;
inline constexpr u32 kControlKey = 8;

// The wheel's codes, which are those of keys.
inline constexpr u32 kWheelUp = 0x7A;
inline constexpr u32 kWheelDown = 0x7B;
inline constexpr u32 kWheelLeft = 0x7C;
inline constexpr u32 kWheelRight = 0x7D;

// A held arrow waits so many of the ten ticks a second before it repeats.
inline constexpr u32 kTicksBeforeRepeat = 3;

// The input of a GM_GOACTIVE, GM_HANDLEINPUT or GM_HANDLESCROLL message.
struct Input {
    u32 info = 0;
    u32 event = 0;  // 0 for a gadget made active by a program
    u32 kind = 0;
    u32 code = 0;
    u32 qualifier = 0;
    i32 x = 0;  // in the gadget's box
    i32 y = 0;

    Input(native::Bus& b, u32 msg)
        : info(b.r32(msg + gpi_GInfo)), event(b.r32(msg + gpi_IEvent)) {
        if (event != 0) {
            kind = b.r8(event + ndk::ie_Class);
            code = b.r16(event + ndk::ie_Code);
            qualifier = b.r16(event + ndk::ie_Qualifier);
        }
        x = static_cast<__INT16_TYPE__>(b.r16(msg + gpi_MouseX));
        y = static_cast<__INT16_TYPE__>(b.r16(msg + gpi_MouseY));
    }
    bool tick() const { return kind == ndk::IECLASS_TIMER; }
    bool pointer() const { return kind == ndk::IECLASS_RAWMOUSE; }
    bool released() const { return pointer() && code == (ndk::IECODE_LBUTTON | ndk::IECODE_UP_PREFIX); }
    // The wheel's notches: down and to the right are positive.
    i32 wheel_down() const { return code == kWheelDown ? 1 : code == kWheelUp ? -1 : 0; }
    i32 wheel_right() const { return code == kWheelRight ? 1 : code == kWheelLeft ? -1 : 0; }
};

}
